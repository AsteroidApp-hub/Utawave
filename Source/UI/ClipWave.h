// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "TimelineScene.h"

namespace ClipWave
{
    // クリップの波形 [fileStart, + secs] を area に描く。まだ読めていなければ何も描かない
    void draw(juce::Graphics&, AudioClip&, juce::Rectangle<int> area, double fileStart, double secs, float height, juce::Colour);
    // 振幅の倍率 (クリップのゲイン × 縦の拡大)。1 = ピーク 0dB が行の高さいっぱい
    float heightOf(const TimelineScene&, const AudioClip&);
}

/** 波形を画像に描いておき、条件が同じ間は貼るだけにする。画像はクリップが持つ (AudioClip::WaveformCache)。
    短いクリップは全体を 1 枚に、1 枚に収まらない長いクリップは見えている所とその左右だけを帯にして持つ。 */
class ClipWaveImages
{
public:
    explicit ClipWaveImages(TimelineScene& s) : scene(s) {}

    void draw(juce::Graphics&, AudioClip&, juce::Rectangle<int> box, juce::Colour);

    // 動かしている間は作り直さず、前の画像を伸び縮み / 平行移動して貼る。止まったら settle して描き直す
    bool zooming { false }, scrolling { false };
    bool settle() { const bool was = zooming || scrolling; zooming = scrolling = false; return was; }   // 描き直しが要れば true

    juce::Rectangle<int> screen;   // 画面全体。部分的に描き直す時も、長いクリップの帯はこの幅で用意する

    // 画像のメモリ上限 (WaveformImageBudget)。新しく画像を作った描画のあとだけ確かめる
    void setBudgetBytes(size_t bytes) { budgetBytes = bytes; }
    void trimIfGrown();

private:
    struct Look { juce::Rectangle<int> box; juce::Colour colour; float height; float pixelScale; };
    void drawWhole(juce::Graphics&, AudioClip&, const Look&, int pixelW, int pixelH);
    void drawBand(juce::Graphics&, AudioClip&, const Look&);

    TimelineScene& scene;
    size_t         budgetBytes { (size_t) 256 * 1024 * 1024 };
    bool           grew { false };
};
