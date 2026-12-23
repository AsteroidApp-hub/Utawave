// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>

// サンプリングレートの変換 (r8brain)。取り込みと書き出しで共通。
// 長い音声を一度にメモリへ載せないで済むように、少しずつ読んで、できた分から渡す
class RateConversion
{
public:
    RateConversion(double from, double to, int numChannels) : fromRate(from), toRate(to), channels(numChannels) {}

    juce::int64 convertedLength(juce::int64 length) const { return (juce::int64) ((double) length * toRate / fromRate); }

    // read:  into の先頭に、元の音声の position から num サンプルを入れる
    // write: できた分 (前から順)。false を返すと中断する
    // 戻り値 = 最後まで渡せたか
    using Read  = std::function<void(juce::AudioBuffer<float>& into, juce::int64 position, int num)>;
    using Write = std::function<bool(const juce::AudioBuffer<float>&)>;
    bool run(juce::int64 length, const Read&, const Write&) const;

private:
    const double fromRate, toRate;
    const int    channels;
};
