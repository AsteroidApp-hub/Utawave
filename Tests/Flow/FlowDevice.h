// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "../../Source/Audio/AudioEngine.h"

// 通しテスト用の仮のオーディオ機器。本物の機器は一切開かない (マイクの許可も求めない)。
//
// 入力には「何サンプル目か」が読み取れる値を流す: 入力 1 は +(k+1)/131072、入力 2 は -(k+1)/131072
// (k = 流したサンプル数を 65536 で割った余り)。録音した WAV を読めば、抜け・重なりが無いか、
// 再生位置のどこで鳴った音がどこに置かれたか、どちらの入力が録れたかが分かる。
class FlowDevice
{
public:
    static constexpr int kPeriod = 65536;

    static FlowDevice& get();

    // ── テストから変える設定 ──
    std::atomic<AudioEngine*> engine { nullptr };   // 再生位置を控えるために見るエンジン
    std::atomic<bool> hang   { false };             // 機器が応答しなくなった状態
    std::atomic<bool> silent { false };             // 入力が無音 (マイクの許可が無い時と同じ)
    std::atomic<int>  numInputs { 2 };              // 次に開く時から効く
    std::atomic<int>  latencyIn { 0 }, latencyOut { 0 };
    std::atomic<int>  onlyRate { 0 };               // 0 でなければ、このサンプリングレートでしか動かない機器

    void resetSettings()
    {
        hang = false; silent = false; numInputs = 2; latencyIn = 0; latencyOut = 0; onlyRate = 0;
        const juce::ScopedLock sl(lock);
        blocks.clear();
    }

    // 出力に出た最大の音量 (前回読んでから)
    float takeOutputPeak() { return outPeak.exchange(0.0f); }
    std::atomic<int> brokenOutput { 0 };            // 出力に出た壊れた値 (NaN / 無限大) の数

    static float inputValue(juce::int64 index, int channel)
    {
        const float v = (float) (index % kPeriod + 1) / 131072.0f;
        return channel == 0 ? v : -v;
    }
    // 録音した値 → 何サンプル目か (0..65535)。入力の値でなければ -1
    static int indexOf(float value)
    {
        const double k = std::abs((double) value) * 131072.0 - 1.0;
        const auto i = (int) std::lround(k);
        return (std::abs(k - i) < 1.0e-3 && i >= 0 && i < kPeriod) ? i : -1;
    }

    // 再生位置 sec を通った時に流れていた入力が、何サンプル目か (ループで何度も通れば複数)
    std::vector<juce::int64> inputIndicesAt(double sec) const
    {
        const juce::ScopedLock sl(lock);
        std::vector<juce::int64> out;
        for (const auto& b : blocks)
            if (sec >= b.pos - 1.0e-9 && sec < b.pos + b.num / b.sampleRate - 1.0e-9)
                out.push_back(b.index + (juce::int64) std::llround((sec - b.pos) * b.sampleRate));
        return out;
    }

    // ── 機器側から呼ぶ ──
    struct Block { juce::int64 index; double pos; int num; double sampleRate; };
    void addBlock(const Block& b) { const juce::ScopedLock sl(lock); blocks.push_back(b); }
    void forgetBlocks() { const juce::ScopedLock sl(lock); std::vector<Block>().swap(blocks); }
    void addOutputPeak(float p) { if (p > outPeak.load()) outPeak = p; }

private:
    juce::CriticalSection lock;
    std::vector<Block>    blocks;
    std::atomic<float>    outPeak { 0.0f };
};
