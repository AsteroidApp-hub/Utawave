// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — 音のエンジンの部品 (遅れのそろえ・画面からの受け渡し・録音の書き込み・メトロノーム・遅れの補正) のユニットテスト。
// 機器もスレッドも使わず、部品だけを動かす。expect は ASCII。

#include <JuceHeader.h>
#include "../Source/Audio/DelayLine.h"
#include "../Source/Audio/LatencyCompensation.h"
#include "../Source/Audio/Metronome.h"
#include "../Source/Audio/RecordingFeed.h"
#include "../Source/Audio/SharedWithAudio.h"

class EngineUnitTests : public juce::UnitTest
{
public:
    EngineUnitTests() : juce::UnitTest("EngineUnits", "Audio") {}

    void runTest() override
    {
        beginTest("delay line: any block size gives the same delayed signal");
        for (const int delay : { 0, 1, 37, 128, 500 })
            for (const int block : { 1, 64, 113, 128, 700 })   // 700 = 用意した大きさ (128) より長いブロック
            {
                DelayLine line;
                line.prepare(delay, delay + 128);
                bool same = true;
                for (int from = 0; from < 2100; from += block)
                {
                    juce::AudioBuffer<float> audio(2, block);
                    for (int i = 0; i < block; ++i)
                    {
                        audio.setSample(0, i, (float) (from + i + 1));
                        audio.setSample(1, i, (float) -(from + i + 1));
                    }
                    line.process(audio, block);
                    for (int i = 0; i < block; ++i)
                    {
                        const float want = (float) juce::jmax(0, from + i + 1 - delay);
                        same = same && audio.getSample(0, i) == want && audio.getSample(1, i) == -want;
                    }
                }
                expect(same, "delay " + juce::String(delay) + " block " + juce::String(block));
            }

        beginTest("shared value: the old one is freed only after the audio side lets go");
        {
            SharedWithAudio<int> value(std::make_shared<int>(1));
            auto held = value.get();                      // 音のスレッドが使っている
            std::weak_ptr<int> old = held;
            value.publish(std::make_shared<int>(2));
            value.publish(std::make_shared<int>(3));
            expectEquals(*value.get(), 3);
            expect(! value.sweep(), "still in use");
            expectEquals(*held, 1);
            held.reset();
            expect(! old.expired(), "must not be freed by the audio side");
            expect(value.sweep());
            expect(old.expired());
        }

        beginTest("shared value: publishAndWait waits for every older one");
        {
            SharedWithAudio<int> value(std::make_shared<int>(1));
            auto held = value.get();
            value.publish(std::make_shared<int>(2));      // held は 2 つ前のものになる
            std::weak_ptr<int> old = held;
            std::atomic<bool> letGo { false };
            std::thread audio([&, mine = std::move(held)]() mutable
            {
                juce::Thread::sleep(30);
                letGo = true;
                mine.reset();
            });
            value.publishAndWait(std::make_shared<int>(3));
            expect(letGo.load(), "came back too early");
            expect(old.expired());
            audio.join();
        }

        beginTest("latency: what a recording is shifted by");
        {
            LatencyCompensation latency;
            latency.setDevice(48000.0, 480, 960);
            latency.setPlayback(4800);
            latency.setPreference(true, 0.0);
            expectWithinAbsoluteError(latency.getRoundTripSecs(), 0.03, 1e-12);
            expectWithinAbsoluteError(latency.getOutputSecs(),    0.02, 1e-12);
            expectWithinAbsoluteError(latency.getRecordingSecs(), 0.13, 1e-12);
            latency.setPreference(true, -5.0);
            expectWithinAbsoluteError(latency.getRecordingSecs(), 0.125, 1e-12);
            latency.setPreference(false, 12.0);           // 自動を切っても、手で足した分は効く
            expectWithinAbsoluteError(latency.getRecordingSecs(), 0.012, 1e-12);
        }

        beginTest("metronome: the fader, mute and tempo changes");
        {
            Metronome metronome;
            metronome.followFader(0.0f, false);
            expect(metronome.isEnabled());
            expectWithinAbsoluteError(metronome.getVolume(), 0.5f, 1e-6f);
            metronome.followFader(-6.0f, true);
            expect(! metronome.isEnabled());
            expectWithinAbsoluteError(metronome.getVolume(), 0.5f * juce::Decibels::decibelsToGain(-6.0f), 1e-6f);

            metronome.setBpm(120.0);
            expectWithinAbsoluteError(metronome.blockAt(3.0, nullptr).beats, 6.0, 1e-9);
            AppSettings song;
            song.initialBpm = 120.0;
            song.bpmChanges = { { 2.0, 60.0 } };          // 2 秒 (4 拍) から半分の速さ
            const auto b = metronome.blockAt(3.0, &song);
            expectWithinAbsoluteError(b.beats, 5.0, 1e-9);
            expectWithinAbsoluteError(b.beatsPerSec, 1.0, 1e-9);
        }

        beginTest("recording feed: starts at the asked position and counts what it wrote");
        {
            juce::TimeSliceThread disk("feed test");
            disk.startThread();
            std::vector<float> left(256, 0.25f), right(256, -0.5f);
            const float* in[] = { left.data(), right.data() };
            juce::MemoryBlock file;
            {
                auto writer = makeWriter(file, disk, 2);
                RecordingFeed feed;
                expectEquals(feed.getFirstWritePos(9.0), 9.0);
                expect(std::isinf(feed.getMuteFrom()));
                feed.setTargets({ { writer.get(), nullptr, 0, true } });
                feed.setActive(true, 2.0, 1.0);           // 2 秒から録る。1 秒からの音もファイルに残す
                expectEquals(feed.getMuteFrom(), 2.0);

                const auto to = feed.getConfig();
                feed.write(*to, in, 2, 256, 0.5, 3);      // まだ手前
                expectEquals((int) feed.getSampleCount(), 0);
                expectEquals(feed.getLoopWraps(5), 0);
                feed.write(*to, in, 2, 256, 1.0, 3);
                feed.write(*to, in, 2, 256, 1.1, 3);
                expectEquals((int) feed.getSampleCount(), 512);
                expectEquals(feed.getFirstWritePos(9.0), 1.0);
                expectEquals(feed.getLoopWraps(5), 2);    // 書き始めてからの分だけ
                expectWithinAbsoluteError(feed.getPeak(), 0.25f, 1e-6f);
                expectEquals(feed.getDroppedBlocks(), 0);

                feed.loopWrapped(*to, 0.25);              // 2 周目からは、ループの先頭から録る
                expectEquals(feed.getMuteFrom(), 0.25);
                feed.write(*to, in, 2, 256, 0.25, 4);
                expectEquals((int) feed.getSampleCount(), 768);
                feed.setActive(false);
                expectEquals(feed.getFirstWritePos(9.0), 1.0);   // 止めた後も、置く時に読める
            }
            const auto audio = read(file);
            expectEquals(audio.getNumSamples(), 768);
            expectWithinAbsoluteError(audio.getSample(0, 700), 0.25f, 1e-4f);
            expectWithinAbsoluteError(audio.getSample(1, 700), -0.5f, 1e-4f);
        }

        beginTest("recording feed: a stereo track on a mono device gets the same sound twice");
        {
            juce::TimeSliceThread disk("feed test");
            disk.startThread();
            std::vector<float> only(256, 0.25f);
            const float* in[] = { only.data() };
            juce::MemoryBlock file;
            {
                auto writer = makeWriter(file, disk, 2);
                RecordingFeed feed;
                feed.setTargets({ { writer.get(), nullptr, 3, true } });   // 無くなった入力を指している
                feed.setActive(true);
                feed.write(*feed.getConfig(), in, 1, 256, 0.0, 0);
                feed.setTargets({});
            }
            const auto audio = read(file);
            expectEquals(audio.getNumSamples(), 256);
            expectWithinAbsoluteError(audio.getSample(0, 100), 0.25f, 1e-4f);
            expectWithinAbsoluteError(audio.getSample(1, 100), 0.25f, 1e-4f);
        }
    }

private:
    // メモリの中の WAV へ、裏のスレッドで書くもの
    static std::unique_ptr<RecordingFeed::Writer> makeWriter(juce::MemoryBlock& file, juce::TimeSliceThread& disk, int channels)
    {
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::MemoryOutputStream>(file, false);
        auto writer = juce::WavAudioFormat().createWriterFor(stream, juce::AudioFormatWriterOptions{}.withSampleRate(48000.0)
                                                                         .withNumChannels(channels).withBitsPerSample(24));
        return std::make_unique<RecordingFeed::Writer>(writer.release(), disk, 32768);
    }

    static juce::AudioBuffer<float> read(const juce::MemoryBlock& file)
    {
        std::unique_ptr<juce::AudioFormatReader> reader(juce::WavAudioFormat().createReaderFor(new juce::MemoryInputStream(file, false), true));
        if (reader == nullptr) return {};
        juce::AudioBuffer<float> audio((int) reader->numChannels, (int) reader->lengthInSamples);
        reader->read(&audio, 0, audio.getNumSamples(), 0, true, true);
        return audio;
    }
};

static EngineUnitTests engineUnitTests;
