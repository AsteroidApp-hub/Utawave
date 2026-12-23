// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <atomic>
#include <cmath>
#include "PanLaw.h"

// レベルメーター 1 本 (入力 / トラック / マスターで共通)。audio thread が書き、画面が読む
struct LevelMeter
{
    static constexpr float kFloorDb = -96.0f;

    std::atomic<float> peakDb { kFloorDb };
    std::atomic<float> vuDb   { kFloorDb };
    float              vu     { 0.0f };       // audio thread 専用 (VU の平滑化の途中の値)

    // VU は約 300ms の平均 (IEC 268-17)。ブロックごとに掛ける係数なので、長さから求める
    static float coefFor(double sampleRate, int numSamples)
    {
        if (sampleRate <= 0.0 || numSamples <= 0) return 0.97f;
        return (float) std::exp(-((double) numSamples / sampleRate) / 0.300);
    }

    static float peakOf(const float* data, int numSamples)
    {
        const auto r = juce::FloatVectorOperations::findMinAndMax(data, numSamples);
        return juce::jmax(std::abs(r.getStart()), std::abs(r.getEnd()));
    }

    void measure(float peak, float coef)
    {
        if (! std::isfinite(peak)) peak = 0.0f;   // 壊れた値が平均に残り続けないように
        peakDb.store(toDb(peak));
        vu = vu * coef + peak * (1.0f - coef);
        vuDb.store(toDb(vu));
    }

    // 音が来ない間、約 0.4〜0.5 秒かけて下げる
    void decay(float coef)
    {
        if (const float db = peakDb.load(); db > kFloorDb)
            peakDb.store(toDb(juce::Decibels::decibelsToGain(db, kFloorDb) * 0.80f));
        vu *= coef;
        vuDb.store(toDb(vu));
    }

    void showSilence()     { peakDb.store(kFloorDb); vuDb.store(kFloorDb); }
    bool isSilent() const  { return peakDb.load() <= kFloorDb && vu < 1.0e-7f; }

private:
    static float toDb(float gain) { return juce::Decibels::gainToDecibels(gain, kFloorDb); }
};

struct StereoMeter
{
    LevelMeter l, r;

    // gains = トラックの音量とパン (フェーダーの後のレベルを出す)
    void measure(const juce::AudioBuffer<float>& buf, int numSamples, float coef, PanGains gains = {})
    {
        l.measure(buf.getMagnitude(0, 0, numSamples) * gains.l, coef);
        r.measure(buf.getMagnitude(1, 0, numSamples) * gains.r, coef);
    }

    // 下がりきっていれば何もしない (止まっている間の負荷を抑える)
    void decay(float coef)
    {
        if (l.isSilent() && r.isSilent()) return;
        l.decay(coef);
        r.decay(coef);
    }
};
