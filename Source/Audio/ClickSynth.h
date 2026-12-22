// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <cmath>
#include <limits>
#include "../AppSettings.h"

// クリック音 (メトロノーム) の合成。再生 (audio thread) と書き出しがそれぞれ 1 つずつ持つ。
// 合成だけを担当し、CLICK トラックの INS / 音量 / パンは呼び出し側が後段で掛ける。確保・ロックはしない。
class ClickSynth
{
public:
    struct Block
    {
        double posSecs     { 0.0 };     // ブロック先頭の時刻
        double beats       { 0.0 };     // 曲頭からの累積拍数 (テンポ変更を積分済み)
        double beatsPerSec { 2.0 };
        double rateMul     { 1.0 };     // 1 = 拍ごと、2 = 倍、0.5 = 半分
        int    beatsPerBar { 4 };       // 拍子変更が無い時の 1 小節の拍数
        int    sound       { 0 };
        bool   accent      { true };
        const AppSettings* settings { nullptr };   // 途中の拍子変更 (無ければ beatsPerBar)
    };

    // 次のブロックで、鳴らす拍を位置から決め直す (停止・ループの折り返し)
    void reset() noexcept            { lastBeat = kUnset; }
    bool isRinging() const noexcept  { return envelope > 0.001; }

    // out (モノ) へ書く (加算ではない)。allowNew=false は鳴っている音の余韻だけを出す
    void render(float* out, int numSamples, double sampleRate, const Block& b, bool allowNew) noexcept
    {
        syncToPosition(b);
        nextPosSecs = b.posSecs + (double) numSamples / sampleRate;

        for (int i = 0; i < numSamples; ++i)
        {
            const double secs = (double) i / sampleRate;
            const int beat = subBeatAt((b.beats + b.beatsPerSec * secs) * b.rateMul);
            if (beat > lastBeat && b.posSecs + secs >= 0.0)
            {
                lastBeat = beat;   // 鳴らさない間も進める (ソロ解除などで拍の途中から鳴らさない)
                if (allowNew) strike(beat, b);
            }

            out[i] = isRinging() ? nextSample(b, sampleRate) : 0.0f;
        }
    }

private:
    static constexpr int kUnset = std::numeric_limits<int>::min();

    int    lastBeat     { kUnset };
    double lastRateMul  { 1.0 };
    double nextPosSecs  { -1.0 };   // 前のブロックの終わり (位置が飛んだかの判定)
    double envelope     { 0.0 };
    double phase        { 0.0 };
    double freq         { 1000.0 };
    bool   isDownbeat   { false };
    juce::Random rng;

    // 時刻の足し算の誤差 (7.9999999999) で、拍が 1 サンプル遅れないようにする
    static int subBeatAt(double subBeats) noexcept { return (int) std::floor(subBeats + 1.0e-7); }

    void syncToPosition(const Block& b) noexcept
    {
        const double start = b.beats * b.rateMul;
        const int    beat  = subBeatAt(start);
        // 前のブロックの続きなら決め直さない。拍の途中でテンポが遅くなると拍数がわずかに戻ることが
        // あり、そこで決め直すと同じ拍が 2 回鳴る (BPM の変更などで大きく動いた時だけ決め直す)
        const bool continuous = lastBeat != kUnset && std::abs(b.posSecs - nextPosSecs) < 1.0e-6;
        const bool jumped     = start < (double) lastBeat - 0.5 || beat > lastBeat + 1;

        if (! continuous || jumped || b.rateMul != lastRateMul)
        {
            lastRateMul = b.rateMul;
            // 拍の頭ちょうどから始まる時はその拍を鳴らす。拍の途中からなら次の拍まで鳴らさない
            lastBeat = std::abs(start - std::round(start)) < 1.0e-6 ? (int) std::round(start) - 1 : beat;
        }
    }

    void strike(int beat, const Block& b) noexcept
    {
        envelope = 1.0;
        phase    = 0.0;

        // このクリックが小節の頭か (倍速・半分の時は、実際の拍に乗るものだけが候補)
        const double realBeat    = (double) beat / b.rateMul;
        const int    realBeatInt = (int) std::round(realBeat);
        isDownbeat = std::abs(realBeat - (double) realBeatInt) < 0.01
                     && (b.settings == nullptr || b.settings->meterChanges.empty()
                             ? realBeatInt % b.beatsPerBar == 0
                             : b.settings->isDownbeatAtBeat(realBeatInt));

        const bool high = b.accent && isDownbeat;
        switch (b.sound)
        {
            case 0:  freq = high ? 1500.0 : 1000.0; break;  // Beep
            case 1:  freq = high ? 2000.0 : 1500.0; break;  // Stick
            case 2:  freq = high ? 800.0  : 600.0;  break;  // Cowbell
            case 3:  freq = high ? 600.0  : 400.0;  break;  // Wood
            case 4:  freq = high ? 2200.0 : 1700.0; break;  // Tick
            case 5:  freq = high ? 1200.0 : 900.0;  break;  // Bell
            default: freq = 1000.0;
        }
    }

    float nextSample(const Block& b, double sampleRate) noexcept
    {
        phase += 2.0 * juce::MathConstants<double>::pi * freq / sampleRate;

        float s = 0.0f;
        switch (b.sound)
        {
            case 1:   // Stick: ノイズ
                s = (rng.nextFloat() * 2.0f - 1.0f) * (float) envelope * 0.7f;
                break;
            case 2:   // Cowbell: 矩形波
                s = (std::sin(phase) > 0 ? 1.0f : -1.0f) * (float) envelope * 0.5f;
                break;
            case 3:   // Wood: 三角波 + ノイズ
                s = (float) ((std::asin(std::sin(phase)) / juce::MathConstants<double>::halfPi) * envelope) * 0.5f
                    + (rng.nextFloat() * 2.0f - 1.0f) * (float) envelope * 0.2f;
                break;
            case 4:   // Tick: サイン + 急な減衰
                s = (float) (std::sin(phase) * envelope * envelope);
                break;
            case 5:   // Bell: サイン + 鐘らしい不協倍音
                s = (float) ((std::sin(phase) + std::sin(phase * 2.756) * 0.5) * envelope * 0.6);
                break;
            default:  // Beep: サイン
                s = (float) (std::sin(phase) * envelope);
        }
        s *= b.accent ? (isDownbeat ? 1.3f : 0.85f) : 1.0f;

        envelope *= (b.sound == 1 || b.sound == 4) ? 0.997 : 0.9985;   // Stick / Tick は速く消える
        if (envelope < 0.001) envelope = 0.0;
        return s;
    }
};
