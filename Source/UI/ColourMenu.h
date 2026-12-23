// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "ActionMenu.h"
#include "../Tracks/Track.h"

// 色を選ぶ項目を並べる (トラックとクリップで共通。色はトラックの自動の色と同じ 8 色)
inline void addColourItems(ActionMenu& menu, std::function<void(juce::Colour)> choose)
{
    static const char* const names[] { "Blue", "Green", "Red", "Orange", "Purple", "Cyan", "Pink", "Steel" };
    for (int i = 0; i < (int) std::size(names); ++i)
    {
        juce::PopupMenu::Item item(names[i]);
        item.colour = Track::paletteColour(i);
        menu.add(std::move(item), [choose, colour = item.colour] { choose(colour); });
    }
}
