// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — 録音の書き込み失敗 (CheckedAudioWriter) とオーディオ機器の停止検出 (DeviceWatchdog) の
// ユニットテスト。expect は ASCII。

#include <JuceHeader.h>
#include "../Source/Audio/DeviceWatchdog.h"
#include "../Source/Recording/CheckedAudioWriter.h"

namespace
{

// 決めたバイト数を超えると書けなくなるストリーム (ディスクが一杯になった状況の代わり)
struct LimitedStream final : public juce::OutputStream
{
    explicit LimitedStream(juce::int64 l) : limit(l) {}
    void flush() override {}
    bool setPosition(juce::int64 p) override { pos = p; return true; }
    juce::int64 getPosition() override { return pos; }
    bool write(const void*, size_t n) override
    {
        if (pos + (juce::int64) n > limit) return false;
        pos += (juce::int64) n;
        return true;
    }
    juce::int64 limit, pos { 0 };
};

class AudioHealthTests : public juce::UnitTest
{
public:
    AudioHealthTests() : juce::UnitTest("Audio health (write failures / device watchdog)") {}

    std::shared_ptr<std::atomic<bool>> runWriter(juce::int64 limit, int bits)
    {
        auto failed = std::make_shared<std::atomic<bool>>(false);
        std::unique_ptr<juce::OutputStream> os = std::make_unique<LimitedStream>(limit);
        using SF = juce::AudioFormatWriterOptions::SampleFormat;
        auto inner = juce::WavAudioFormat().createWriterFor(os, juce::AudioFormatWriterOptions{}
            .withSampleRate(48000.0).withNumChannels(2).withBitsPerSample(bits)
            .withSampleFormat(bits == 32 ? SF::floatingPoint : SF::integral));
        expect(inner != nullptr, "inner writer");
        if (inner == nullptr) return failed;

        juce::TimeSliceThread thread("test-writer");
        thread.startThread();
        {
            juce::AudioFormatWriter::ThreadedWriter tw(
                new CheckedAudioWriter(std::move(inner), failed), thread, 65536);
            juce::AudioBuffer<float> b(2, 4096);
            b.clear();
            for (int i = 0; i < 8; ++i) expect(tw.write(b.getArrayOfReadPointers(), 4096));
        }   // 残りを書き切って閉じる
        thread.stopThread(2000);
        return failed;
    }

    void runTest() override
    {
        beginTest("CheckedAudioWriter: reports a failing disk, stays quiet when all is written");
        for (int bits : { 16, 24, 32 })
        {
            expect(! runWriter(1 << 24, bits)->load(), "no failure with enough space");
            expect(runWriter(20000, bits)->load(), "failure reported when the disk is full");
        }

        beginTest("CheckedAudioWriter: written file reads back intact");
        for (int bits : { 24, 32 })
        {
            auto f = juce::File::createTempFile(".wav");
            {
                std::unique_ptr<juce::OutputStream> os = f.createOutputStream();
                using SF = juce::AudioFormatWriterOptions::SampleFormat;
                CheckedAudioWriter w(juce::WavAudioFormat().createWriterFor(os, juce::AudioFormatWriterOptions{}
                    .withSampleRate(48000.0).withNumChannels(1).withBitsPerSample(bits)
                    .withSampleFormat(bits == 32 ? SF::floatingPoint : SF::integral)),
                    std::make_shared<std::atomic<bool>>(false));
                juce::AudioBuffer<float> b(1, 1000);
                for (int i = 0; i < 1000; ++i) b.setSample(0, i, 0.5f);
                expect(w.writeFromAudioSampleBuffer(b, 0, 1000));
            }
            juce::AudioFormatManager fm; fm.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> r(fm.createReaderFor(f));
            expect(r != nullptr && r->lengthInSamples == 1000, "length");
            if (r != nullptr)
            {
                juce::AudioBuffer<float> b(1, 1000);
                r->read(&b, 0, 1000, 0, true, false);
                expectWithinAbsoluteError(b.getSample(0, 999), 0.5f, 1.0e-5f);
            }
            r.reset();
            f.deleteFile();
        }

        using W = DeviceWatchdog;
        using E = W::Event;
        auto in = [](bool rec, bool dev, const char* id, juce::uint32 count)
        { W::Input i; i.active = true; i.recording = rec; i.hasDevice = dev; i.deviceId = id; i.callbackCount = count; return i; };
        // n 回 tick して最初に出たイベントを返す
        auto run = [](W& w, W::Input i, int n, bool counting)
        {
            for (int k = 0; k < n; ++k)
            {
                if (counting) ++i.callbackCount;
                if (auto e = w.tick(i); e != E::none) return e;
            }
            return E::none;
        };

        beginTest("DeviceWatchdog: quiet while the device keeps running");
        { W w; expect(run(w, in(true, true, "A", 0), 500, true) == E::none); }

        beginTest("DeviceWatchdog: stall or missing device is reported after the grace period");
        {
            W w; expect(run(w, in(false, true, "A", 7), W::kStallTicks, false) == E::none, "within grace");
            expect(w.tick(in(false, true, "A", 7)) == E::lost, "stalled");
            W w2; expect(run(w2, in(true, false, "", 0), W::kStallTicks + 1, true) == E::lost, "no device");
        }

        beginTest("DeviceWatchdog: short interruption is ignored");
        {
            W w;
            expect(run(w, in(true, true, "A", 1), W::kStallTicks - 5, false) == E::none);
            expect(w.tick(in(true, true, "A", 2)) == E::none, "resumed");
            expect(run(w, in(true, true, "A", 2), W::kStallTicks - 5, false) == E::none, "counter restarted");
        }

        beginTest("DeviceWatchdog: switching device stops recording but not playback");
        {
            W w; w.tick(in(true, true, "A", 1));
            expect(w.tick(in(true, true, "B", 2)) == E::changed, "recording");
            W p; p.tick(in(false, true, "A", 1));
            expect(p.tick(in(false, true, "B", 2)) == E::none, "playback");
            expect(p.tick(in(true, true, "B", 3)) == E::none, "punch-in takes B as the base");
            expect(p.tick(in(true, true, "A", 4)) == E::changed);
        }

        beginTest("DeviceWatchdog: idle, or choosing a device in the settings, is not watched");
        {
            W w; auto i = in(false, false, "", 0);
            i.settingsOpen = true;
            expect(run(w, i, 200, false) == E::none, "settings open");
            i.settingsOpen = false; i.active = false;
            expect(run(w, i, 200, false) == E::none, "idle");
        }
    }
};

AudioHealthTests audioHealthTests;

} // namespace
