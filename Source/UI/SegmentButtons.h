// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "../AppColours.h"

// 横につながった「どれか 1 つを選ぶ」ボタン
namespace SegmentButtons
{
    // group は、同じ親の中で他と重ならない番号
    inline void setUp(std::initializer_list<juce::TextButton*> row, int group)
    {
        for (auto* b : row)
        {
            b->setColour(juce::TextButton::buttonColourId,   AppColours::buttonBg);
            b->setColour(juce::TextButton::buttonOnColourId, AppColours::accent);
            b->setColour(juce::TextButton::textColourOffId,  AppColours::textDim);
            b->setColour(juce::TextButton::textColourOnId,   juce::Colours::white);
            b->setClickingTogglesState(true);
            b->setRadioGroupId(group);
            b->setWantsKeyboardFocus(false);
            // 両端だけ角を丸くする
            b->setConnectedEdges((b == *row.begin()     ? 0 : juce::Button::ConnectedOnLeft)
                               | (b == *(row.end() - 1) ? 0 : juce::Button::ConnectedOnRight));
        }
    }

    // 同じ幅で左から並べる (端数は最後のボタンに足す)
    inline void layOut(std::initializer_list<juce::TextButton*> row, juce::Rectangle<int> area)
    {
        const int w = area.getWidth() / (int) row.size();
        for (auto* b : row) b->setBounds(b == *(row.end() - 1) ? area : area.removeFromLeft(w));
    }
}
