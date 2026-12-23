// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 画面の部品を画像に描いて、その指紋 (1 画素でも違えば変わる短い文字列) を返す。作り直しの前後を比べるテスト用

#pragma once
#include <JuceHeader.h>

inline juce::String pictureHash(juce::Component& c, const juce::File& keepAt = {})
{
    if (c.getWidth() <= 0 || c.getHeight() <= 0) return "-";
    juce::Image img(juce::Image::ARGB, c.getWidth(), c.getHeight(), true, juce::SoftwareImageType());
    { juce::Graphics g(img); c.paintEntireComponent(g, true); }
    const juce::Image::BitmapData d(img, juce::Image::BitmapData::readOnly);
    juce::uint64 h = 1469598103934665603ull;
    for (int y = 0; y < d.height; ++y)
        for (int x = 0; x < d.width; ++x)
            h = (h ^ *reinterpret_cast<const juce::uint32*>(d.getPixelPointer(x, y))) * 1099511628211ull;
    if (keepAt != juce::File())
    {
        keepAt.getParentDirectory().createDirectory();
        keepAt.deleteFile();
        juce::FileOutputStream os(keepAt);
        juce::PNGImageFormat().writeImageToStream(img, os);
    }
    return juce::String::toHexString((juce::int64) h).substring(0, 10);
}
