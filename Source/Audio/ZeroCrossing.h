// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>

// 「クロスフェードをゼロクロス点でつなぐ」: フェードの始まり / 終わりの角を、波形が 0 をまたぐ位置へ
// 少しだけ動かして、プチッという音を抑える。自動クロスフェード (再生時) と X キーの両方が使う
namespace ZeroCrossing
{
    constexpr double kSearchSecs = 0.011;   // 動かしてよい上限

    // ファイルの atSec から、いちばん近い 0 をまたぐ位置までの秒数 (backward = 手前へ探す)。
    // 近くに無い・読めない時は 0 = 動かさない
    inline double distance(juce::AudioFormatReader* reader, double atSec, bool backward)
    {
        if (reader == nullptr || reader->sampleRate <= 0.0) return 0.0;
        const auto origin  = juce::jmax((juce::int64) 0, (juce::int64) (atSec * reader->sampleRate));
        const auto range = (juce::int64) (kSearchSecs * reader->sampleRate);
        const auto start = backward ? juce::jmax((juce::int64) 0, origin - range) : origin;
        const int  n     = (int) (backward ? origin - start : range);
        if (n < 2) return 0.0;

        juce::AudioBuffer<float> buf(1, n);
        buf.clear();
        reader->read(&buf, 0, n, start, true, false);
        const float* x = buf.getReadPointer(0);
        for (int k = 1; k < n; ++k)
        {
            const int i = backward ? n - k : k;   // i - 1 と i の間を、近い方から順に見る
            if ((x[i - 1] <= 0.0f) != (x[i] <= 0.0f)) return (double) (backward ? origin - (start + i) : (juce::int64) k) / reader->sampleRate;
        }
        return 0.0;
    }
}
