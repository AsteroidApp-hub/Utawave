// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// でたらめに組んだ曲を「再生した音」と「書き出した音」で 1 サンプルずつ比べる。
// 利用者が聞いて決めた音と、できあがったファイルの音が違うのを見つけるためのテスト。
// 種を変える: UTAWAVE_PLAY_SEEDS=開始,個数

#include "RandomSong.h"

using namespace RandomSong;

struct PlaybackExportTests : public juce::UnitTest
{
    PlaybackExportTests() : juce::UnitTest("Playback matches export") {}
    juce::File dir;

    static juce::AudioBuffer<float> play(Song& s, int samples)
    {
        s.start();
        s.engine.setPosition(s.from);
        s.engine.play();
        juce::AudioBuffer<float> out(2, samples + s.block);
        out.clear();
        for (int at = 0, k = 0; at < samples; at += s.block, ++k)
        {
            float* ch[2] = { out.getWritePointer(0, at), out.getWritePointer(1, at) };
            s.engine.audioDeviceIOCallbackWithContext(nullptr, 0, ch, 2, juce::jmin(s.block, samples + s.block - at), {});
            if ((k & 63) == 0) juce::Thread::sleep(1);   // 先読みに追いつかせる
        }
        s.engine.stop();
        return out;
    }

    static constexpr int kStartFade = 256;   // 再生の出だしに入る、プチ音を防ぐ短いフェード

    static float worst(const juce::AudioBuffer<float>& live, const juce::AudioBuffer<float>& file, int shift, int& at)
    {
        float m = 0.0f; at = -1;
        const int n = juce::jmin(file.getNumSamples(), live.getNumSamples() - shift);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = kStartFade; i < n; ++i)
            {
                const float d = std::abs(live.getSample(ch, i + shift) - file.getSample(ch, i));
                if (! (d <= m)) { m = d; at = i; }
            }
        return m;
    }

    void compare(juce::int64 seed, bool effects)
    {
        const auto src = sourcesFor(dir, rateOf(seed));
        Song a(seed, src, effects), b(seed, src, effects);
        const int samples = (int) (a.length * a.rate);
        const int look = (int) std::ceil(a.rate * 0.003) + 2;      // マキシマイザー 1 段ぶんの先読み
        auto live = play(a, samples + look * 8);

        b.start();
        juce::AudioBuffer<float> file;
        b.engine.renderOfflineRange(b.from, b.from + b.length, file);
        expectEquals(file.getNumSamples(), samples, "length");

        // 再生はプラグインの先読みのぶんだけ遅れて聞こえる (書き出しは前へ詰める)
        const int shift = (int) std::lround(a.engine.getPlaybackLatencySecs() * a.rate);
        expect(shift <= look * 8, "delay is within the recorded length");
        int at = 0;
        const float diff = worst(live, file, shift, at);
        // 出だしのフェードで、ゲートの開く時刻などがごくわずかに変わる
        const bool same = diff <= (effects ? 5.0e-4f : 1.0e-4f);
        if (! same)
            logMessage("  seed " + juce::String(seed) + (effects ? " fx: " : " dry: ") + a.about + "\n  worst "
                       + juce::String(diff, 6) + " at " + juce::String(at / a.rate, 4) + " s (sample " + juce::String(at)
                       + "), playback " + juce::String(live.getSample(0, at + shift), 6) + ", export "
                       + juce::String(file.getSample(0, at), 6));
        expect(same, "seed " + juce::String(seed) + (effects ? " fx" : " dry") + " differs by " + juce::String(diff, 6));
    }

    void runTest() override
    {
        dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("UtawavePlaybackExport" + juce::String(juce::Time::getHighResolutionTicks()));
        writeSources(dir);
        juce::int64 first = 1; int count = 12;
        if (const auto v = juce::SystemStats::getEnvironmentVariable("UTAWAVE_PLAY_SEEDS", {}); v.isNotEmpty())
        {
            first = v.upToFirstOccurrenceOf(",", false, false).getLargeIntValue();
            count = juce::jmax(1, v.fromFirstOccurrenceOf(",", false, false).getIntValue());
        }
        beginTest("random songs without effects");
        for (int i = 0; i < count; ++i) compare(first + i, false);
        beginTest("random songs with effects");
        for (int i = 0; i < count; ++i) compare(first + i, true);
        dir.deleteRecursively();
    }
};

static PlaybackExportTests playbackExportTests;
