// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "../Tracks/AudioClip.h"

// タイムラインの描画で共通に使う小さな部品 (TimelineView_Drawing.cpp / TimelineView_DrawClip.cpp)
namespace TimelineDraw
{
// 毎回作らないで使い回す
inline const juce::Font& smallFont() { static const juce::Font f { juce::FontOptions(9.5f) };  return f; }
inline const juce::Font& nameFont()  { static const juce::Font f { juce::FontOptions(10.0f) }; return f; }

// フェードの曲線を x から幅 w に描く。rising = 左下から右上へ (フェードイン)
inline void fadeCurve(juce::Graphics& g, float x, float w, float bottom, float height, bool rising, FadeCurve curve, float alpha)
{
    juce::Path path;
    const int segments = juce::jmax(8, (int) (w / 3.0f));
    for (int i = 0; i <= segments; ++i)
    {
        const float t = (float) i / (float) segments;
        const float gain = juce::jlimit(0.0f, 1.0f, AudioClip::applyFadeCurve(rising ? t : (1.0f - t), curve));
        const juce::Point<float> at { x + t * w, bottom - gain * height };
        if (i == 0) path.startNewSubPath(at);
        else        path.lineTo(at);
    }
    g.setColour(juce::Colours::white.withAlpha(alpha));
    g.strokePath(path, juce::PathStrokeType(1.4f));
}

// クリップの角の三角 (掴む所)。直角を (x, y) に置き、dx / dy (±1) の向きへ広がる。マウスが載っていれば大きく濃く
inline void cornerHandle(juce::Graphics& g, float x, float y, float dx, float dy, juce::Colour colour, float alpha, bool hot)
{
    const float size = hot ? 11.0f : 9.0f;
    juce::Path tri;
    tri.addTriangle(x, y, x + dx * size, y, x, y + dy * size);
    g.setColour(colour.withAlpha(hot ? 1.0f : alpha));
    g.fillPath(tri);
    g.setColour(juce::Colours::black.withAlpha(hot ? 0.5f : 0.35f));
    g.strokePath(tri, juce::PathStrokeType(1.0f));
}
}
