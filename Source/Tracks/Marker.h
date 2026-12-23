// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>

// 曲の中の目印 (Aメロ・サビ等)
struct Marker
{
    double       time   { 0.0 };
    juce::String name;
    juce::Colour colour { 0xffffaa44 };   // 橙
};
