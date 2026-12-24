// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 画面の操作と音の処理が、同じ瞬間に同じものへ触れた時のテスト。めったに起きない順番を、
// Source/RacePoint.h の印でスレッドを止めて必ず起こす。
//
// 今ある他のテストを、ぶつかりやすい状態で動かす時は UTAWAVE_RACE=30 (千分率) を付けて実行する。

#include <JuceHeader.h>
#include <cstring>
#include <thread>
#include "RandomSong.h"
#include "../Source/RacePoint.h"
#include "../Source/Recording/RecordingManager.h"
#include "../Source/VST/PluginChain.h"

namespace
{
constexpr double kRate  = 48000.0;
constexpr int    kBlock = 480;

// 指定の印を通ったスレッドを、放すまで 1 回だけ止める
class HoldAt
{
public:
    explicit HoldAt(const char* pointName) : target(pointName),
        fn([this](const char* n)
        {
            if (std::strcmp(n, target) != 0 || taken.exchange(true)) return;
            reached.signal();
            go.wait(5000);
        })
    { RacePoint::hook.store(&fn); }
    ~HoldAt() { go.signal(); RacePoint::hook.store(nullptr); }

    bool waitUntilReached() { return reached.wait(5000); }
    void release()          { released = true; go.signal(); }

    std::atomic<bool> released { false };

private:
    const char* target;
    std::atomic<bool> taken { false };
    juce::WaitableEvent reached, go;
    std::function<void(const char*)> fn;
};

// 準備が済む前や、片付けた後に音を渡されたら数える
class PickyPlugin : public juce::AudioPluginInstance
{
public:
    PickyPlugin() : juce::AudioPluginInstance(BusesProperties()
        .withInput("In", juce::AudioChannelSet::stereo()).withOutput("Out", juce::AudioChannelSet::stereo())) {}

    static inline std::atomic<int> unready { 0 }, played { 0 };
    std::atomic<bool> ready { false };

    const juce::String getName() const override { return "Picky"; }
    void prepareToPlay(double, int) override    { juce::Thread::sleep(1); ready = true; }
    void releaseResources() override            { ready = false; }
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override { ++played; if (! ready) ++unready; }
    using juce::AudioProcessor::processBlock;
    double getTailLengthSeconds() const override { return 0.0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override {}
    void setStateInformation(const void*, int) override {}
    void fillInPluginDescription(juce::PluginDescription& d) const override { d.name = "Picky"; }
};

class ThreadRaceTests : public juce::UnitTest
{
public:
    ThreadRaceTests() : juce::UnitTest("Thread races") {}

    void runTest() override
    {
        dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile("UtawaveRaces", "");
        dir.createDirectory();
        testClearWaitsForOlderLists();
        testStopWaitsForOlderWriters();
        testPluginIsNeverUsedBeforeItIsReady();
        testRecordRightBeforeTheLoopEnd();
        testLiveWaveform();
        dir.deleteRecursively();
    }

private:
    juce::File dir;

    static void block(AudioEngine& e, float input = 0.0f)
    {
        juce::AudioBuffer<float> in(2, kBlock), out(2, kBlock);
        for (int ch = 0; ch < 2; ++ch) juce::FloatVectorOperations::fill(in.getWritePointer(ch), input, kBlock);
        e.audioDeviceIOCallbackWithContext(in.getArrayOfReadPointers(), 2, out.getArrayOfWritePointers(), 2, kBlock, {});
    }

    struct Scene
    {
        juce::AudioFormatManager fmt;
        std::unique_ptr<TrackManager> tm;
        RandomSong::SizedDevice device { kRate, kBlock };
        AudioEngine engine;
        Scene() { fmt.registerBasicFormats(); tm = std::make_unique<TrackManager>(fmt); }
        void start() { engine.audioDeviceAboutToStart(&device); engine.preparePlayback(*tm); }
    };

    // 音の処理が「2 つ前の一覧」を使っている間に、編集 (新しい一覧) → トラックの削除 と続いた時。
    // 直前の一覧だけを待つと、まだ使われているトラックを片付けてしまう
    void testClearWaitsForOlderLists()
    {
        beginTest("removing a track waits for sound that still uses an older list");
        Scene s; s.tm->addTrack({}, false); s.start();
        s.engine.play();

        HoldAt hold("audio.grabbed");
        std::thread audio([&] { block(s.engine); });
        expect(hold.waitUntilReached());
        s.engine.preparePlayback(*s.tm);                 // 編集: 新しい一覧に替わる
        s.engine.setMonitorChain(nullptr, 0, false, 0.0f, 0.0f);
        std::thread later([&] { juce::Thread::sleep(60); hold.release(); });
        s.engine.clearPlayback();                        // ここから戻ったらトラックを消してよい
        expect(hold.released.load(), "came back while the sound was still using the track");
        audio.join(); later.join();
        s.engine.stop();
    }

    // 録音の書き込み先も同じ。R を押してすぐ止めた時に、書き込み中のファイルを閉じてしまう
    void testStopWaitsForOlderWriters()
    {
        beginTest("closing a recording waits for sound that still writes to it");
        Scene s; s.start();
        LiveRecordingBuffer first, second;
        first.reset(); second.reset();
        s.engine.getRecordingFeed().setTargets({ { nullptr, &first, 0, false } });

        HoldAt hold("audio.grabbed");
        std::thread audio([&] { block(s.engine); });
        expect(hold.waitUntilReached());
        s.engine.getRecordingFeed().setRetrospectiveLiveBuffer(&second);    // R: 波形の表示先だけを替える (待たない)
        std::thread later([&] { juce::Thread::sleep(60); hold.release(); });
        s.engine.getRecordingFeed().setTargets({});            // 停止: ここから戻ったらファイルを閉じてよい
        expect(hold.released.load(), "came back while the sound was still writing");
        audio.join(); later.join();
        s.engine.getRecordingFeed().setRetrospective({});

        // モニターの返しに使う INS も、音量などを変えた直後に消されることがある
        s.engine.setMonitorChain(nullptr, 0, false, 0.0f, 0.0f);
        HoldAt hold2("audio.grabbed");
        std::thread audio2([&] { block(s.engine); });
        expect(hold2.waitUntilReached());
        s.engine.setMonitorChain(nullptr, 0, false, 0.5f, 0.0f);
        std::thread later2([&] { juce::Thread::sleep(60); hold2.release(); });
        s.engine.clearPlayback();
        expect(hold2.released.load());
        audio2.join(); later2.join();
    }

    // 「準備済み」の印は準備が終わってから付ける。音の処理は印を見て呼ぶので、先に付けると準備の途中で呼ばれる
    void testPluginIsNeverUsedBeforeItIsReady()
    {
        beginTest("a plugin gets no sound before it is ready or after it was released");
        PickyPlugin::unready = 0; PickyPlugin::played = 0;
        PluginChain chain;
        chain.addPlugin(std::make_unique<PickyPlugin>());
        const std::function<void(const char*)> slow = [](const char* n)
        {
            if (std::strcmp(n, "chain.prepare") == 0 || std::strcmp(n, "chain.process") == 0) juce::Thread::sleep(1);
        };
        RacePoint::hook.store(&slow);
        std::atomic<bool> done { false };
        std::thread audio([&]
        {
            juce::AudioBuffer<float> buf(2, kBlock); juce::MidiBuffer midi;
            while (! done)
            {
                for (const double rate : { 44100.0, 48000.0 })
                    if (chain.isPreparedFor(rate, kBlock)) chain.processBlock(buf, midi);
                std::this_thread::yield();
            }
        });
        for (int i = 0; i < 40; ++i)
        {
            chain.prepareToPlay(i % 2 == 0 ? 44100.0 : 48000.0, kBlock);
            juce::Thread::sleep(3);
            chain.releaseResources();
        }
        done = true; audio.join();
        RacePoint::hook.store(nullptr);
        expectGreaterThan(PickyPlugin::played.load(), 5, "the plugin was used");
        expectEquals(PickyPlugin::unready.load(), 0, "never while it was not ready");
    }

    // ループ再生中、末尾の直前で R を押すと、録音の準備をしている間に先頭へ戻ることがある。
    // 歌い手が狙うのはちょうどループの頭なので、珍しくない。最初の 1 周から録れていること
    void testRecordRightBeforeTheLoopEnd()
    {
        beginTest("R just before the loop end records from the very next round");
        const double blockSecs = kBlock / kRate, loopStart = 0.5, loopEnd = loopStart + 40 * blockSecs;
        for (const char* point : { "before", "record.ready", "record.targets", "after" })
        {
            Scene s; s.start();
            auto* t = s.tm->addTrack({}, false); t->setRecArmed(true);
            RecordingManager mgr(s.engine, *s.tm, s.fmt);
            const auto folder = dir.getChildFile(point);
            mgr.getAudioFolder = [folder] { return folder; };
            mgr.setBitDepth(32);
            const auto run = [&](int blocks)   // 入力の値 = その瞬間の再生位置
            {
                juce::AudioBuffer<float> in(1, kBlock), out(2, kBlock);
                while (--blocks >= 0)
                {
                    const double pos = s.engine.getCurrentPositionSeconds();
                    for (int i = 0; i < kBlock; ++i) in.setSample(0, i, (float) (pos + i / kRate));
                    s.engine.audioDeviceIOCallbackWithContext(in.getArrayOfReadPointers(), 1, out.getArrayOfWritePointers(), 2, kBlock, {});
                }
            };
            s.engine.setLoopRange(loopStart, loopEnd, true);
            s.engine.setPosition(loopEnd - 2 * blockSecs);
            s.engine.play();
            run(1);

            const double pressed = s.engine.getCurrentPositionSeconds();
            s.engine.resetLoopWrapCount();
            const std::function<void(const char*)> turn = [&](const char* n) { if (std::strcmp(n, point) == 0) run(3); };
            if (std::strcmp(point, "before") == 0) run(3);
            RacePoint::hook.store(&turn);
            expect(mgr.startRecording(pressed, pressed, true, loopStart, loopEnd));
            RacePoint::hook.store(nullptr);
            for (int i = 0; i < 40 + 40 + 10; ++i) { run(1); mgr.followLoop(); }
            mgr.stopRecording(s.engine.getCurrentPositionSeconds());
            s.engine.stop();

            const juce::String who = juce::String(point) + ": ";
            std::vector<AudioClip*> takes;
            for (int li = 1; li < t->getLaneCount(); ++li)
                for (auto& c : t->getLane(li)->clips) takes.push_back(c.get());
            expectEquals((int) takes.size(), 3, who + "takes");   // 折り返す前の一瞬だけのテイクは残さない
            if (takes.empty()) continue;
            auto* firstRound = takes[0];
            expectWithinAbsoluteError(firstRound->getStartPosition(), loopStart, 3.5 * blockSecs, who + "the first round is there");
            expectWithinAbsoluteError(firstRound->getEndPosition(), loopEnd, 1.0e-6, who + "up to the loop end");
            for (auto* c : takes)
            {
                std::unique_ptr<juce::AudioFormatReader> reader(s.fmt.createReaderFor(c->getFile()));
                expect(reader != nullptr); if (reader == nullptr) continue;
                expect((c->getFileOffset() + c->getDuration()) * kRate <= reader->lengthInSamples + 2, who + "no empty take");
                for (const double part : { 0.05, 0.5, 0.95 })
                {
                    juce::AudioBuffer<float> one(1, 1);
                    const double at = c->getDuration() * part;
                    reader->read(&one, 0, 1, (juce::int64) std::llround((c->getFileOffset() + at) * kRate), true, false);
                    expectWithinAbsoluteError((double) one.getSample(0, 0), c->getStartPosition() + at, 3.0 / kRate, who + "sound in place");
                }
            }
        }
    }

    // 録音中の波形は、音の処理が書き、画面が読む。周回ごとの描き直しと重なっても壊れた値を読まない
    void testLiveWaveform()
    {
        beginTest("the live waveform can be read while it is written and restarted");
        LiveRecordingBuffer live; live.reset();
        std::atomic<bool> done { false };
        std::thread audio([&]
        {
            std::vector<float> d(2560, 0.5f);
            for (int i = 0; i < 4000; ++i) { live.pushSamples(d.data(), (int) d.size()); if (i % 50 == 49) live.reset(); }
            done = true;
        });
        int wrong = 0;
        while (! done)
            for (int i = 0, n = live.getPeakCount(); i < n; ++i) if (live.getPeak(i) != 0.5f) ++wrong;
        audio.join();
        expectEquals(wrong, 0);
    }
};

static ThreadRaceTests threadRaceTests;
} // namespace
