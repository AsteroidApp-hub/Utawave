// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <vector>
#include <algorithm>
#include "../AppSettings.h"

// ARA の MusicalContext に渡すテンポ/拍子 (純関数・JUCE/ARA 非依存)。
// Utawave のモデルは「1 拍 = 四分音符・1 小節 = numerator 拍」なので、ARA の quarter 位置は
// AppSettings::beatsAtTime と一致する (分母は小節長に使わず表示用に渡すだけ)。
namespace AraMusicMath
{
struct TempoPoint { double timeSec; double quarters; };
struct BarSignature { int numerator; int denominator; double quarters; };

// ARA のテンポ表は 2 点以上の折れ線 (点と点の間は一定テンポ)。曲頭 + 各テンポ変化点 +
// 最後のテンポを定義するための 1 拍先の点を返す。
inline std::vector<TempoPoint> tempoMap(const AppSettings& s)
{
    std::vector<TempoPoint> out;
    out.push_back({ 0.0, 0.0 });
    for (auto& bc : s.bpmChanges)
        if (bc.timeSec > out.back().timeSec + 1.0e-9)
            out.push_back({ bc.timeSec, s.beatsAtTime(bc.timeSec) });
    const double lastT = out.back().timeSec;
    const double bpm   = std::max(1.0, s.bpmAtTime(lastT));
    out.push_back({ lastT + 60.0 / bpm, s.beatsAtTime(lastT) + 1.0 });
    return out;
}

// 曲頭と各拍子変化の小節頭 (quarter 位置)。
inline std::vector<BarSignature> barSignatures(const AppSettings& s)
{
    std::vector<BarSignature> out;
    int num = std::max(1, s.meterNumerator), den = std::max(1, s.meterDenominator);
    out.push_back({ num, den, 0.0 });
    double quarters = 0.0;
    int prevBar = 0;
    for (auto& mc : s.meterChanges)
    {
        if (mc.barIndex <= prevBar) continue;
        quarters += (double) (mc.barIndex - prevBar) * num;
        prevBar = mc.barIndex;
        num = std::max(1, mc.numerator);
        den = std::max(1, mc.denominator);
        out.push_back({ num, den, quarters });
    }
    return out;
}
} // namespace AraMusicMath
