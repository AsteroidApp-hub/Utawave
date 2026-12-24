// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — AudioClip (波形まわり) のユニットテスト
//
// オーディオデバイス / GUI 不要・決定論的に、クリップの基礎演算を検証する:
//   ・フェード曲線 applyFadeCurve (4 種、端点/クランプ/中点/単調性)
//   ・ゲインエンベロープ getEnvelopeDBAt (空/単点/補間/外挿/ゼロ除算回避)
//   ・フェード長 / 尺 / fileOffset のクランプ (setFadeIn/OutSecs, setDuration, setFileOffset)
//   ・isSameContinuousAudio (分割片の判定 = クロスフェード抑止/許可の土台)
//
// AudioClip 構築は AudioFormatManager& + AudioThumbnailCache& が要るが、デコードは
// getThumbnail/getOrCreateReader/refreshThumbnail まで起きないのでダミー File で可。
// AudioFormatManager は各テストのローカルに持つ (静的にすると終了時 leak assertion)。
// ExportEngineTests.cpp が main() を持つので、ここは静的インスタンスを置くだけ。expect は ASCII。

#include <JuceHeader.h>
#include <cmath>
#include "../Source/Tracks/AudioClip.h"

namespace
{
static bool approxEq(double a, double b, double eps) { return std::abs(a - b) < eps; }

class AudioClipTests : public juce::UnitTest
{
public:
    AudioClipTests() : juce::UnitTest("AudioClip (waveform)") {}

    void runTest() override
    {
        beginTest("trimmedEnvelope: the curve stays with the audio when the left edge moves");
        {
            const std::vector<GainPoint> src { { 0.0, -12.0f }, { 1.0, 0.0f }, { 3.0, -6.0f } };
            for (double start : { 0.0, 0.5, 2.0, -1.5 })
            {
                const auto out = AudioClip::trimmedEnvelope(src, start);
                for (double t : { 2.0, 2.5, 3.0, 4.0 })
                    expectWithinAbsoluteError(AudioClip::envelopeDBAt(out, t - start),
                                              AudioClip::envelopeDBAt(src, t), 1.0e-4f);
            }
            expect(AudioClip::trimmedEnvelope({}, 1.0).empty(), "nothing stays nothing");
            expectEquals((int) AudioClip::trimmedEnvelope(src, 9.0).size(), 1, "past the last point: constant");
        }

        testApplyFadeCurve();
        testEnvelope();
        testFadeAndDurationClamp();
        testFileOffsetClamp();
        testSameContinuousAudio();
        testThumbnailSharing();
    }

    // ── 波形の共有: 同じファイル (場所と内容が同じ) のクリップは 1 つの波形を使う ──
    // 分割クリップやテイクがクリップごとにファイル全体を読み直さないため (計測で発見)
    void testThumbnailSharing()
    {
        beginTest("thumbnail is shared between clips of the same file, not across files/caches/contents");
        auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("UtawaveThumbShare");
        dir.deleteRecursively(); dir.createDirectory();
        auto writeWav = [](const juce::File& f, int samples)
        {
            f.deleteFile();
            std::unique_ptr<juce::OutputStream> os(f.createOutputStream());
            juce::WavAudioFormat wav;
            auto w = wav.createWriterFor(os, juce::AudioFormatWriterOptions{}.withSampleRate(48000.0)
                                                 .withNumChannels(1).withBitsPerSample(16));
            juce::AudioBuffer<float> b(1, samples);
            for (int i = 0; i < samples; ++i) b.setSample(0, i, 0.25f * std::sin(0.05f * (float) i));
            w->writeFromAudioSampleBuffer(b, 0, samples);
        };
        auto fa = dir.getChildFile("a.wav"), fb = dir.getChildFile("b.wav");
        writeWav(fa, 48000);
        writeWav(fb, 24000);

        juce::AudioFormatManager fmt; fmt.registerBasicFormats();
        juce::AudioThumbnailCache cache(16), otherCache(16);
        {
            AudioClip a1(fa, 0.0, 1.0, fmt, cache), a2(fa, 1.0, 0.5, fmt, cache);
            AudioClip b1(fb, 0.0, 0.5, fmt, cache);
            AudioClip aOther(fa, 0.0, 1.0, fmt, otherCache);
            expect(&a1.getThumbnail() == &a2.getThumbnail(), "same file -> same thumbnail");
            expect(&a1.getThumbnail() != &b1.getThumbnail(), "different file -> own thumbnail");
            expect(&a1.getThumbnail() != &aOther.getThumbnail(), "different cache -> own thumbnail");

            // ファイルを差し替えたクリップは共有中の波形を書き換えず、相手側の波形へ付け替える
            a2.setFile(fb);
            expect(&a2.getThumbnail() == &b1.getThumbnail(), "setFile switches to the other file's thumbnail");
            expect(a1.getThumbnail().getHashCode() == contentHashForFile(fa), "a1 keeps its own file's thumbnail");

            // 内容が変わったファイル (録音の確定など) は新しい波形になる
            juce::Thread::sleep(20);
            writeWav(fa, 96000);
            fa.setLastModificationTime(juce::Time::getCurrentTime() + juce::RelativeTime::seconds(5));
            AudioClip a3(fa, 0.0, 2.0, fmt, cache);
            expect(&a3.getThumbnail() != &a1.getThumbnail(), "changed contents -> new thumbnail");

            // 確定時の読み直しは、共有している相手の分もまとめて済む (二重に読まない)
            a1.refreshThumbnail();
            expectEquals(a1.getThumbnail().getHashCode(), contentHashForFile(fa), "refresh picks up new contents");
        }

        // 先に作ったクリップが消えても、残ったクリップの波形は生きていて読み終わる
        {
            auto first  = std::make_unique<AudioClip>(fb, 0.0, 0.5, fmt, cache);
            auto second = std::make_unique<AudioClip>(fb, 0.0, 0.5, fmt, cache);
            expect(&first->getThumbnail() == &second->getThumbnail(), "shared before the first owner dies");
            first.reset();
            bool loaded = false;
            for (int i = 0; i < 400 && ! loaded; ++i)
            {
                loaded = second->getThumbnail().isFullyLoaded();
                if (! loaded) juce::Thread::sleep(10);
            }
            expect(loaded, "remaining clip's thumbnail still finishes loading");
            expect(second->getThumbnail().getTotalLength() > 0.4, "and has the file's length");
            // 全員が消えた後に作り直すと新しい波形になる (古い登録を使い回さない)
            second.reset();
            AudioClip third(fb, 0.0, 0.5, fmt, cache);
            expect(third.getThumbnail().getHashCode() == contentHashForFile(fb), "fresh thumbnail after all owners died");
        }
        dir.deleteRecursively();
    }

    // ── フェード曲線 ──
    void testApplyFadeCurve()
    {
        beginTest("applyFadeCurve: endpoints, clamping, midpoints, monotonic");
        const FadeCurve curves[] = { FadeCurve::Linear, FadeCurve::Logarithmic,
                                     FadeCurve::EqualPower, FadeCurve::SCurve };
        for (auto c : curves)
        {
            expect(approxEq(AudioClip::applyFadeCurve(0.0f, c), 0.0, 1e-5), "t=0 -> 0");
            expect(approxEq(AudioClip::applyFadeCurve(1.0f, c), 1.0, 1e-5), "t=1 -> 1");
            expect(approxEq(AudioClip::applyFadeCurve(-0.5f, c), 0.0, 1e-5), "t<0 clamps to 0");
            expect(approxEq(AudioClip::applyFadeCurve(1.5f, c), 1.0, 1e-5), "t>1 clamps to 1");

            // 単調非減少
            float prev = -1.0f;
            bool mono = true;
            for (int i = 0; i <= 20; ++i)
            {
                const float g = AudioClip::applyFadeCurve((float) i / 20.0f, c);
                if (g < prev - 1e-4f) mono = false;
                prev = g;
            }
            expect(mono, "monotonic non-decreasing");
        }

        // 中点の既知値
        expect(approxEq(AudioClip::applyFadeCurve(0.5f, FadeCurve::Linear), 0.5, 1e-4),
               "Linear midpoint = 0.5");
        expect(approxEq(AudioClip::applyFadeCurve(0.5f, FadeCurve::Logarithmic), std::sqrt(0.5), 1e-4),
               "Logarithmic midpoint ~0.707");
        expect(approxEq(AudioClip::applyFadeCurve(0.5f, FadeCurve::EqualPower),
                        std::sin(0.5 * juce::MathConstants<double>::halfPi), 1e-4),
               "EqualPower midpoint ~0.707");
        expect(approxEq(AudioClip::applyFadeCurve(0.5f, FadeCurve::SCurve), 0.5, 1e-4),
               "SCurve midpoint = 0.5");
    }

    // ── ゲインエンベロープ ──
    void testEnvelope()
    {
        beginTest("getEnvelopeDBAt: empty/single/interp/extrapolate/3-point/duplicate-time");
        juce::AudioFormatManager fmt; fmt.registerBasicFormats();
        juce::AudioThumbnailCache cache(8);
        AudioClip clip(juce::File(), 0.0, 4.0, fmt, cache);

        // 空 -> 0dB
        expect(approxEq(clip.getEnvelopeDBAt(1.0), 0.0, 1e-5), "empty envelope -> 0dB");

        // 単点 -> どこでもその値
        clip.getGainPointsRW().push_back({ 1.0, -6.0f });
        expect(approxEq(clip.getEnvelopeDBAt(0.0), -6.0, 1e-5), "single point (before) -> its value");
        expect(approxEq(clip.getEnvelopeDBAt(3.0), -6.0, 1e-5), "single point (after) -> its value");

        // 2 点 {(0,-12),(2,0)} の中点 t=1 -> -6
        clip.getGainPointsRW().clear();
        clip.getGainPointsRW().push_back({ 0.0, -12.0f });
        clip.getGainPointsRW().push_back({ 2.0,   0.0f });
        expect(approxEq(clip.getEnvelopeDBAt(1.0), -6.0, 1e-4), "2-point interp midpoint -6dB");
        expect(approxEq(clip.getEnvelopeDBAt(-1.0), -12.0, 1e-5), "before first -> first value");
        expect(approxEq(clip.getEnvelopeDBAt(5.0),   0.0, 1e-5), "after last -> last value");

        // 3 点 {(0,0),(1,-6),(3,-6)} の区間選択
        clip.getGainPointsRW().clear();
        clip.getGainPointsRW().push_back({ 0.0,  0.0f });
        clip.getGainPointsRW().push_back({ 1.0, -6.0f });
        clip.getGainPointsRW().push_back({ 3.0, -6.0f });
        expect(approxEq(clip.getEnvelopeDBAt(0.5), -3.0, 1e-4), "first segment interp -3dB");
        expect(approxEq(clip.getEnvelopeDBAt(2.0), -6.0, 1e-4), "second (flat) segment -6dB");

        // 同時刻の重複点でもクラッシュせず有限値を返す。t==front.time の早期 return 経路を通る
        // (内部の jmax(1e-6, b.time-a.time) ゼロ幅ガードは防御的で、通常クエリでは到達しない)。
        clip.getGainPointsRW().clear();
        clip.getGainPointsRW().push_back({ 1.0, -6.0f });
        clip.getGainPointsRW().push_back({ 1.0,  0.0f });
        const double v = clip.getEnvelopeDBAt(1.0);
        expect(std::isfinite(v), "duplicate-time points return a finite value");
    }

    // ── フェード / 尺のクランプ ──
    void testFadeAndDurationClamp()
    {
        beginTest("setFadeIn/OutSecs + setDuration re-clamp");
        juce::AudioFormatManager fmt; fmt.registerBasicFormats();
        juce::AudioThumbnailCache cache(8);
        AudioClip clip(juce::File(), 0.0, 4.0, fmt, cache);

        clip.setFadeInSecs(10.0);
        expect(approxEq(clip.getFadeInSecs(), 2.0, 1e-9), "fadeIn clamps to duration*0.5");
        clip.setFadeInSecs(-1.0);
        expect(approxEq(clip.getFadeInSecs(), 0.0, 1e-9), "fadeIn clamps to >= 0");
        clip.setFadeOutSecs(10.0);
        expect(approxEq(clip.getFadeOutSecs(), 2.0, 1e-9), "fadeOut clamps to duration*0.5");

        // 尺を縮めると既存フェードを再クランプ (fadeIn+fadeOut > duration を防ぐ)
        clip.setFadeInSecs(2.0);
        clip.setFadeOutSecs(2.0);
        clip.setDuration(1.0);   // duration*0.5 = 0.5
        expect(clip.getFadeInSecs()  <= 0.5 + 1e-9, "fadeIn re-clamped on shrink");
        expect(clip.getFadeOutSecs() <= 0.5 + 1e-9, "fadeOut re-clamped on shrink");
        expect(clip.getFadeInSecs() + clip.getFadeOutSecs() <= clip.getDuration() + 1e-9,
               "fadeIn + fadeOut never exceeds duration");
    }

    void testFileOffsetClamp()
    {
        beginTest("setFileOffset clamps to >= 0");
        juce::AudioFormatManager fmt; fmt.registerBasicFormats();
        juce::AudioThumbnailCache cache(8);
        AudioClip clip(juce::File(), 0.0, 4.0, fmt, cache);
        clip.setFileOffset(-5.0);
        expect(approxEq(clip.getFileOffset(), 0.0, 1e-9), "negative fileOffset -> 0");
        clip.setFileOffset(3.5);
        expect(approxEq(clip.getFileOffset(), 3.5, 1e-9), "positive fileOffset kept");
    }

    // ── 同一連続音声の判定 ──
    void testSameContinuousAudio()
    {
        beginTest("isSameContinuousAudio: split match / different file / different region / 10ms boundary");
        juce::AudioFormatManager fmt; fmt.registerBasicFormats();
        juce::AudioThumbnailCache cache(8);
        const auto tmp   = juce::File::getSpecialLocation(juce::File::tempDirectory);
        const auto fileA = tmp.getChildFile("utawave_xfade_A.wav");   // 実体は不要 (パス比較のみ)
        const auto fileB = tmp.getChildFile("utawave_xfade_B.wav");

        // Cmd+Click 分割: 同一ファイル・連続。anchor (fileOffset - start) が一致
        AudioClip a(fileA, 0.0, 2.0, fmt, cache);                 // anchor = 0 - 0 = 0
        AudioClip b(fileA, 2.0, 2.0, fmt, cache); b.setFileOffset(2.0);   // anchor = 2 - 2 = 0
        expect(AudioClip::isSameContinuousAudio(a, b), "split pieces -> same continuous audio");

        // 別ファイル
        AudioClip d(fileB, 2.0, 2.0, fmt, cache); d.setFileOffset(2.0);
        expect(! AudioClip::isSameContinuousAudio(a, d), "different file -> not same");

        // 同一ファイル・別リージョン (テイク): anchor が異なる
        AudioClip take(fileA, 2.0, 2.0, fmt, cache); take.setFileOffset(0.0);   // anchor = 0 - 2 = -2
        expect(! AudioClip::isSameContinuousAudio(a, take), "same file different region -> not same");

        // 10ms 境界: 9ms 差は同一、11ms 差は別
        AudioClip near9(fileA, 2.0, 2.0, fmt, cache); near9.setFileOffset(2.0 + 0.009);
        expect(AudioClip::isSameContinuousAudio(a, near9), "anchor diff 9ms (<10ms) -> same");
        AudioClip far11(fileA, 2.0, 2.0, fmt, cache); far11.setFileOffset(2.0 + 0.011);
        expect(! AudioClip::isSameContinuousAudio(a, far11), "anchor diff 11ms (>10ms) -> not same");
    }
};

static AudioClipTests audioClipTests;
}
