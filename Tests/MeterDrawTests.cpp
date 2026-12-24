// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — MeterDraw (メーター描画の共通ヘルパ) のユニットテスト
//
// dbToNorm (dB→0..1 正規化) は純関数で、トラックヘッダ (横メーター) とマスターパネル (縦メーター) の両方が依存する。
// 範囲クランプが回帰すると全メーターの見た目が崩れる。
// drawVertical は Graphics を要するため対象外 (描画は目視 QA)。
// expect は ASCII。

#include <JuceHeader.h>
#include "../Source/UI/Meter.h"

namespace
{
class MeterDrawTests : public juce::UnitTest
{
public:
    MeterDrawTests() : juce::UnitTest("MeterDraw") {}

    static bool approx(float a, float b) { return std::abs(a - b) < 1.0e-5f; }

    void runTest() override
    {
        testDbToNorm();
    }

    // ── dbToNorm: -60..0 dB を 0..1 に線形写像し、範囲外はクランプ ──
    void testDbToNorm()
    {
        beginTest("dbToNorm: linear -60..0 dB -> 0..1 with clamping");
        expect(approx(MeterDraw::dbToNorm(-60.0f), 0.0f), "-60 dB -> 0.0 (floor)");
        expect(approx(MeterDraw::dbToNorm(0.0f),   1.0f), "0 dB -> 1.0 (ceil)");
        expect(approx(MeterDraw::dbToNorm(-30.0f), 0.5f), "-30 dB -> 0.5 (midpoint)");
        expect(approx(MeterDraw::dbToNorm(-72.0f), 0.0f), "below -60 dB clamps to 0.0");
        expect(approx(MeterDraw::dbToNorm(6.0f),   1.0f), "above 0 dB clamps to 1.0");
        // カスタム範囲 (-18..0)
        expect(approx(MeterDraw::dbToNorm(-9.0f, -18.0f, 0.0f), 0.5f),
               "custom range -18..0: -9 dB -> 0.5");
        expect(approx(MeterDraw::dbToNorm(-24.0f, -18.0f, 0.0f), 0.0f),
               "custom range: below floor clamps to 0.0");
    }
};

static MeterDrawTests meterDrawTests;
}
