// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — LufsMeter (ITU-R BS.1770 簡易実装) のユニットテスト
//
// インポート時の自動ラウドネス正規化を駆動する測定器。絶対 LUFS は K特性フィルタ応答に
// 依存するので、**第一原理で厳密に導ける相対関係**を中心に検証する:
//   ・線形ゲイン -6dB → -6.02 LU (フィルタは線形なので厳密)
//   ・デュアルモノ → モノ比 +3.01 LU (BS.1770 チャンネル合算)
//   ・K特性の方向: 1kHz は 低域 (20Hz) より明確に大きい (RLB ハイパス)
//   ・ゲート: 無音 / 400ms 未満 → -infinity
// 1.5s 以上の信号を生成すること (400ms ブロック×複数が要る)。
// AudioFormatManager は runTest ローカル。expect は ASCII。

#include <JuceHeader.h>
#include <cmath>
#include <limits>
#include "../Source/Audio/LufsMeter.h"
#include "../Source/Audio/LaneLoudness.h"

namespace
{
class LufsMeterTests : public juce::UnitTest
{
public:
    LufsMeterTests() : juce::UnitTest("LufsMeter") {}

    juce::File dir;

    // 32bit float WAV に正弦波を書く
    juce::File writeSine(const juce::String& name, double sr, double secs,
                         double freq, double amp, int ch)
    {
        auto f = dir.getChildFile(name);
        f.deleteFile();
        std::unique_ptr<juce::OutputStream> os(f.createOutputStream());
        if (os == nullptr) return {};
        juce::WavAudioFormat wav;
        auto w = wav.createWriterFor(os, juce::AudioFormatWriterOptions{}.withSampleRate(sr).withNumChannels(ch).withBitsPerSample(24));
        if (w == nullptr) return {};
        const int n = (int) (sr * secs);
        juce::AudioBuffer<float> buf(ch, n);
        for (int c = 0; c < ch; ++c)
            for (int i = 0; i < n; ++i)
                buf.setSample(c, i,
                    (float) (amp * std::sin(2.0 * juce::MathConstants<double>::pi * freq * i / sr)));
        w->writeFromAudioSampleBuffer(buf, 0, n);
        return f;
    }

    // レーンの測定 (トラックの「ラウドネスを合わせる」)。1 つのファイルを測った値と比べる
    void testLane(juce::AudioFormatManager& fmt)
    {
        using LaneLoudness::Status;
        juce::AudioThumbnailCache cache(4);
        const auto loud  = writeSine("lane_loud.wav",  48000.0, 6.0, 1000.0, 0.5,   1);
        const auto quiet = writeSine("lane_quiet.wav", 48000.0, 6.0, 1000.0, 0.25,  1);
        const auto other = writeSine("lane_other.wav", 44100.0, 6.0, 1000.0, 0.05,  1);
        const auto wide  = writeSine("lane_wide.wav",  48000.0, 6.0, 1000.0, 0.05,  2);
        const auto still = writeSine("lane_still.wav", 48000.0, 6.0, 1000.0, 0.0,   1);
        const double one = LufsMeter::measureFileSegment(loud, fmt, 0.0, 6.0);
        const auto measure = [&](std::vector<std::tuple<juce::File, double, double, double, float>> clips)   // ファイル, 開始, 長さ, ファイル内の位置, ゲイン
        {
            Lane lane;
            for (auto& [file, start, length, offset, gain] : clips)
            {
                auto* c = lane.addClip(file, start, length, fmt, cache);
                c->setFileOffset(offset);
                c->setGain(gain);
            }
            return LaneLoudness::measure(&lane, fmt);
        };

        beginTest("lane: one clip is the same as its file, wherever it is placed");
        auto r = measure({ { loud, 3.0, 6.0, 0.0, 1.0f } });
        expect(r.status == Status::measured); expectWithinAbsoluteError(r.lufs, one, 0.05);
        r = measure({ { loud, 0.0, 2.0, 1.0, 1.0f }, { loud, 9.0, 3.0, 0.0, 1.0f } });
        expectWithinAbsoluteError(r.lufs, one, 0.1, "the gap between clips is not counted");

        beginTest("lane: clip gain counts, and different levels are averaged");
        expectWithinAbsoluteError(measure({ { loud, 0.0, 6.0, 0.0, 0.5f } }).lufs, one - 6.02, 0.05);
        r = measure({ { loud, 0.0, 6.0, 0.0, 1.0f }, { quiet, 6.0, 6.0, 0.0, 1.0f } });
        expectWithinAbsoluteError(r.lufs, one + 10.0 * std::log10((1.0 + 0.25) / 2.0), 0.1);

        beginTest("lane: files of another kind are left out, unreadable ones are skipped");
        expectWithinAbsoluteError(measure({ { loud, 0.0, 6.0, 0.0, 1.0f }, { other, 6.0, 6.0, 0.0, 1.0f }, { wide, 12.0, 6.0, 0.0, 1.0f } }).lufs, one, 0.05);
        expectWithinAbsoluteError(measure({ { dir.getChildFile("gone.wav"), 0.0, 6.0, 0.0, 1.0f }, { loud, 6.0, 6.0, 0.0, 1.0f } }).lufs, one, 0.05);

        beginTest("lane: what cannot be measured says why");
        expect(LaneLoudness::measure(nullptr, fmt).status == Status::noClips);
        expect(measure({}).status == Status::noClips);
        expect(measure({ { dir.getChildFile("gone.wav"), 0.0, 1.0, 0.0, 1.0f } }).status == Status::unreadable);
        expect(measure({ { still, 0.0, 6.0, 0.0, 1.0f } }).status == Status::tooQuiet);
        expect(measure({ { loud, 0.0, 0.2, 0.0, 1.0f } }).status == Status::tooQuiet, "too short");
        expect(measure({ { loud, 0.0, 3.0, 20.0, 1.0f } }).status == Status::tooQuiet, "past the end of the file");
    }

    static bool isNegInf(double v) { return std::isinf(v) && v < 0.0; }

    void runTest() override
    {
        dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("UtawaveLufsTests");
        dir.deleteRecursively(); dir.createDirectory();
        juce::AudioFormatManager fmt; fmt.registerBasicFormats();

        testGainRelationship(fmt);
        testAmplitudeRelationship(fmt);
        testDualMonoVsMono(fmt);
        testKWeightingDirection(fmt);
        testGating(fmt);
        testAbsoluteSanity(fmt);
        testProgressAndCancel(fmt);
        testLane(fmt);

        dir.deleteRecursively();
    }

    // ── 進捗の報告と中断 (取り込み中の音量測定が 100% のまま止まって見えないように) ──
    void testProgressAndCancel(juce::AudioFormatManager& fmt)
    {
        beginTest("measureFileSegment: reports progress up to 1, cancel returns -infinity");
        auto f = writeSine("p.wav", 48000.0, 2.0, 1000.0, 0.5, 1);
        double last = -1.0; bool monotonic = true; int calls = 0;
        const double full = LufsMeter::measureFileSegment(f, fmt, 0.0, 0.0, 1.0f, [&](double p)
        {
            monotonic = monotonic && p >= last; last = p; ++calls; return true;
        });
        expect(std::isfinite(full), "measurement with progress is finite");
        expect(calls > 1 && monotonic && std::abs(last - 1.0) < 1.0e-9, "progress increases to 1");
        const double plain = LufsMeter::measureFileSegment(f, fmt, 0.0, 0.0, 1.0f);
        expectWithinAbsoluteError(full, plain, 1.0e-9, "progress callback does not change the result");
        const double cancelled = LufsMeter::measureFileSegment(f, fmt, 0.0, 0.0, 1.0f, [](double) { return false; });
        expect(std::isinf(cancelled) && cancelled < 0.0, "cancel returns -infinity");
    }

    // ── 線形ゲイン -6dB → -6.02 LU (同一ファイルに gain を掛けるので厳密) ──
    void testGainRelationship(juce::AudioFormatManager& fmt)
    {
        beginTest("measureFileSegment: gain 0.5 -> -6.02 LU (linear, exact)");
        auto f = writeSine("g.wav", 48000.0, 2.0, 1000.0, 0.5, 1);
        const double full = LufsMeter::measureFileSegment(f, fmt, 0.0, 0.0, 1.0f);
        const double half = LufsMeter::measureFileSegment(f, fmt, 0.0, 0.0, 0.5f);
        expect(std::isfinite(full) && std::isfinite(half), "both measurements finite");
        expect(std::abs((full - half) - 6.0206) < 0.05, "halving gain lowers LUFS by ~6.02 LU");
    }

    // ── 振幅 -6dB (別ファイル) でも -6.02 LU ──
    void testAmplitudeRelationship(juce::AudioFormatManager& fmt)
    {
        beginTest("measureFileSegment: half amplitude file -> -6.02 LU");
        auto loud  = writeSine("a1.wav", 48000.0, 2.0, 1000.0, 0.5,  1);
        auto quiet = writeSine("a2.wav", 48000.0, 2.0, 1000.0, 0.25, 1);
        const double lL = LufsMeter::measureFileSegment(loud,  fmt, 0.0, 0.0, 1.0f);
        const double lQ = LufsMeter::measureFileSegment(quiet, fmt, 0.0, 0.0, 1.0f);
        expect(std::abs((lL - lQ) - 6.0206) < 0.1, "half-amplitude file is ~6.02 LU quieter");
    }

    // ── デュアルモノ → モノ比 +3.01 LU (チャンネル合算) ──
    void testDualMonoVsMono(juce::AudioFormatManager& fmt)
    {
        beginTest("measureFileSegment: dual-mono is ~3.01 LU louder than mono (channel summation)");
        auto mono   = writeSine("m1.wav", 48000.0, 2.0, 1000.0, 0.5, 1);
        auto stereo = writeSine("m2.wav", 48000.0, 2.0, 1000.0, 0.5, 2);   // L = R = 同一正弦
        const double lM = LufsMeter::measureFileSegment(mono,   fmt, 0.0, 0.0, 1.0f);
        const double lS = LufsMeter::measureFileSegment(stereo, fmt, 0.0, 0.0, 1.0f);
        expect(std::abs((lS - lM) - 3.0103) < 0.15, "dual-mono ~3.01 LU louder");
    }

    // ── K特性の方向: 1kHz は低域 (20Hz) より明確に大きい (RLB ハイパス) ──
    void testKWeightingDirection(juce::AudioFormatManager& fmt)
    {
        beginTest("measureFileSegment: 1kHz louder than 20Hz at same amplitude (RLB high-pass)");
        auto hi = writeSine("k1.wav", 48000.0, 2.0, 1000.0, 0.5, 1);
        auto lo = writeSine("k2.wav", 48000.0, 2.0,   20.0, 0.5, 1);
        const double lHi = LufsMeter::measureFileSegment(hi, fmt, 0.0, 0.0, 1.0f);
        const double lLo = LufsMeter::measureFileSegment(lo, fmt, 0.0, 0.0, 1.0f);
        expect(std::isfinite(lHi) && std::isfinite(lLo), "both finite");
        expect(lHi > lLo + 3.0, "1kHz clearly louder than 20Hz (K-weighting attenuates lows)");
    }

    // ── ゲート: 無音 / 400ms 未満 → -infinity ──
    void testGating(juce::AudioFormatManager& fmt)
    {
        beginTest("measureFileSegment: silence and <400ms return -infinity");
        auto silent = writeSine("s.wav", 48000.0, 2.0, 1000.0, 0.0, 1);   // 無音
        expect(isNegInf(LufsMeter::measureFileSegment(silent, fmt, 0.0, 0.0, 1.0f)),
               "pure silence -> -infinity (absolute gate)");

        auto tooShort = writeSine("t.wav", 48000.0, 0.3, 1000.0, 0.5, 1);  // 0.3s < 4 chunks(400ms)
        expect(isNegInf(LufsMeter::measureFileSegment(tooShort, fmt, 0.0, 0.0, 1.0f)),
               "under 400ms -> -infinity (insufficient blocks)");

        // 存在しないファイル
        expect(isNegInf(LufsMeter::measureFileSegment(dir.getChildFile("nope.wav"), fmt, 0.0, 0.0, 1.0f)),
               "missing file -> -infinity");
    }

    // ── 絶対値の妥当性 (広めのサニティ) ──
    void testAbsoluteSanity(juce::AudioFormatManager& fmt)
    {
        beginTest("measureFileSegment: full-scale 1kHz sine in a plausible LUFS band");
        auto f = writeSine("abs.wav", 48000.0, 2.0, 1000.0, 1.0, 1);
        const double l = LufsMeter::measureFileSegment(f, fmt, 0.0, 0.0, 1.0f);
        expect(std::isfinite(l), "finite");
        expect(l > -6.0 && l < 2.0, "0 dBFS 1kHz sine measures roughly -1 LUFS (broad sanity band)");
    }
};

static LufsMeterTests lufsMeterTests;
}
