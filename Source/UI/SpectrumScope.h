// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <array>
#include <vector>
#include <cmath>
#include "EffectGraph.h"
#include "../Audio/pitchcore/RealFFT.h"

/**
    スペクトラムアナライザーの共通描画ヘルパ (EQ / ディエッサー で共用)。
    エフェクトの readAnalyzerSamples で取り出した入力波形を Hann 窓 → 自前 RealFFT に通し、
    bin 毎の線形振幅をピーク減衰で時間平滑。draw() で対数周波数軸に**1/6 オクターブの範囲平均**
    (累積和で O(1)) + フラクショナル補間で滑らかな塗り + 上辺ラインを描く (juce_dsp 非依存)。
    インスタンスは message thread から使う (内部に FFT のワークバッファを持つ)。
*/
class SpectrumScope
{
public:
    static constexpr int N = 2048;   // = BuiltInEQ::kAnalyzerSize (2 の冪)

    SpectrumScope()
    {
        for (int i = 0; i < N; ++i)
            window[(size_t) i] = 0.5f - 0.5f * std::cos(2.0f * juce::MathConstants<float>::pi
                                                        * (float) i / (float) (N - 1));
        binMag.assign((size_t) (N / 2 + 1), 0.0f);
        binMagPrefix.assign((size_t) (N / 2 + 2), 0.0f);
    }

    // reader(dest, N): 最新 N サンプルを dest へコピー (= effect.readAnalyzerSamples)
    template <class Reader>
    void update(Reader&& reader)
    {
        const int got = (int) reader(samples.data(), N);
        for (int i = got; i < N; ++i) samples[(size_t) i] = 0.0f;   // 取得不足分は 0 埋め (古い値で FFT しない)
        for (int i = 0; i < N; ++i)
            samples[(size_t) i] *= window[(size_t) i];
        fft.forward(samples.data(), spec.data());

        const float scale = 4.0f / (float) N;   // 0 dBFS 正弦 ≈ 振幅 1
        for (int k = 0; k <= N / 2; ++k)
        {
            const float re = spec[(size_t) (2 * k)], im = spec[(size_t) (2 * k + 1)];
            const float mag = std::sqrt(re * re + im * im) * scale;
            float& s = binMag[(size_t) k];
            s = mag > s ? mag : s * 0.82f + mag * 0.18f;
        }
        binMagPrefix[0] = 0.0f;
        for (int k = 0; k <= N / 2; ++k)
            binMagPrefix[(size_t) (k + 1)] = binMagPrefix[(size_t) k] + binMag[(size_t) k];
    }

    // 横 = 周波数、縦 = levels の目盛りで、塗りと上の線を描く
    void draw(juce::Graphics& g, juce::Rectangle<float> rect, double sampleRate, const EffectGraph::Axis& levels,
              juce::Colour fill, juce::Colour stroke) const
    {
        constexpr double fMin = EffectGraph::FrequencyAxis::kMin, fMax = EffectGraph::FrequencyAxis::kMax;
        const int w = juce::jmax(1, (int) rect.getWidth());
        const double binPerHz = N / juce::jmax(1.0, sampleRate);
        const double octHalf = std::pow(2.0, 1.0 / 12.0);
        const double logRange = std::log(fMax / fMin);

        EffectGraph::FilledLine line(rect);
        for (int px = 0; px <= w; ++px)
        {
            const double fbin = fMin * std::exp((double) px / w * logRange) * binPerHz;
            line.add(rect.getX() + (float) px, levels.toY(rect, 20.0f * std::log10(magnitudeAround(fbin, octHalf) + 1.0e-9f)));
        }
        line.fill(g, fill, 0.40f, 0.05f);
        line.stroke(g, stroke, 1.2f);
    }

private:
    // fbin の前後 (÷ と × octHalf) の平均。低い所は幅が 1 つに満たないので、隣との間を補う
    float magnitudeAround(double fbin, double octHalf) const
    {
        const int lo = juce::jlimit(0, N / 2, (int) std::floor(fbin / octHalf));
        const int hi = juce::jlimit(0, N / 2, (int) std::ceil (fbin * octHalf));
        if (hi > lo)
            return (binMagPrefix[(size_t) (hi + 1)] - binMagPrefix[(size_t) lo]) / (float) (hi - lo + 1);

        const int b0 = juce::jlimit(0, N / 2, (int) std::floor(fbin));
        const int b1 = juce::jmin(N / 2, b0 + 1);
        const float fr = (float) (fbin - b0);
        return binMag[(size_t) b0] * (1.0f - fr) + binMag[(size_t) b1] * fr;
    }

    pitchcore::RealFFT fft { N };
    std::array<float, N>     samples {};
    std::array<float, N>     window {};
    std::array<float, N + 2> spec {};
    std::vector<float> binMag, binMagPrefix;
};
