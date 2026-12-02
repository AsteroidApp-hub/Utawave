// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — 音声ファイルと機器のサンプリングレート照合 (SampleRateCheck) のユニットテスト
//
// 再生/書き出しは音声ファイルを機器のレートでそのまま読むため、レートが違うと音程が変わり
// ブロックごとの不連続 (バリバリ音) が出る (2026-12 のお問い合わせ)。読み込み時に機器へ要求する
// レート (dominantRate) と警告対象 (mismatchedRates) の判定を固定する。expect は ASCII。

#include <JuceHeader.h>
#include "../Source/Audio/SampleRateCheck.h"

namespace
{

class SampleRateCheckTests : public juce::UnitTest
{
public:
    SampleRateCheckTests() : juce::UnitTest("SampleRateCheck (audio file vs device rate)") {}

    void runTest() override
    {
        using namespace SampleRateCheck;

        beginTest("differs: half-hertz tolerance");
        expect(! differs(48000.0, 48000.0));
        expect(! differs(48000.0, 48000.3));
        expect(differs(48000.0, 44100.0));

        beginTest("dominantRate: most clips win, unknown ignored, empty is 0");
        expectEquals(dominantRate({}), 0.0);
        expectEquals(dominantRate({ 0.0, -1.0 }), 0.0);
        expectEquals(dominantRate({ 48000.0 }), 48000.0);
        expectEquals(dominantRate({ 96000.0, 96000.0, 48000.0, 0.0 }), 96000.0);
        expectEquals(dominantRate({ 44100.0, 48000.0, 48000.0 }), 48000.0);

        beginTest("dominantRate: tie prefers the higher rate");
        expectEquals(dominantRate({ 44100.0, 48000.0 }), 48000.0);
        expectEquals(dominantRate({ 96000.0, 48000.0 }), 96000.0);

        beginTest("mismatchedRates: distinct, sorted, excludes device rate and unknown");
        expect(mismatchedRates({ 48000.0, 48000.0 }, 48000.0).empty(), "all match");
        expect(mismatchedRates({}, 48000.0).empty(), "no clips");
        expect(mismatchedRates({ 0.0 }, 48000.0).empty(), "missing files are not reported");
        auto m = mismatchedRates({ 96000.0, 48000.0, 44100.0, 96000.0, 0.0 }, 48000.0);
        expectEquals((int) m.size(), 2);
        if (m.size() == 2)
        {
            expectEquals(m[0], 44100.0);
            expectEquals(m[1], 96000.0);
        }
    }
};

static SampleRateCheckTests sampleRateCheckTests;

} // namespace
