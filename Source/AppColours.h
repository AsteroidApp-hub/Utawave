// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>

namespace AppColours
{
    const juce::Colour background       { 0xff1a1a1a };
    const juce::Colour panelBg          { 0xff242424 };
    const juce::Colour headerBg         { 0xff2c2c2c };
    const juce::Colour trackBg          { 0xff222222 };
    const juce::Colour separator        { 0xff3d3d3d };
    const juce::Colour separatorLight   { 0xff4a4a4a };

    const juce::Colour accent           { 0xffe06422 };
    const juce::Colour accentHover      { 0xffff8040 };

    const juce::Colour text             { 0xffcccccc };
    const juce::Colour textDim          { 0xff787878 };
    const juce::Colour textBright       { 0xffffffff };

    const juce::Colour playGreen        { 0xff3da85a };
    // テイクレーンで Lane 0 に採用中の区間 (選択のオレンジ・範囲選択の青と区別する)
    const juce::Colour takeInUse        { 0xff4fd27b };
    const juce::Colour recRed           { 0xffcc2e2e };
    const juce::Colour stopGrey         { 0xff666666 };
    const juce::Colour buttonBg         { 0xff383838 };
    const juce::Colour buttonHover      { 0xff484848 };

    const juce::Colour meterGreen       { 0xff3dcc5a };
    const juce::Colour meterYellow      { 0xffcccc22 };
    const juce::Colour meterRed         { 0xffcc2e2e };
    const juce::Colour meterBg         { 0xff111111 };

    // 内蔵エフェクトのモダン UI 用アクセント (メーター/カーブ/スペクトラム)
    const juce::Colour fxCyan           { 0xff37c8d4 };
    const juce::Colour fxBlue           { 0xff2f7fb0 };

    const juce::Colour rulerBg          { 0xff202020 };
    const juce::Colour rulerText        { 0xff909090 };
    const juce::Colour rulerLine        { 0xff404040 };
    const juce::Colour rulerLineBright  { 0xff606060 };
    const juce::Colour playhead         { 0xffeeaa33 };
}
