// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — PluginChain の安全網ユニットテスト
//
// (1) 出力サニタイズ: プラグインが内部再構成中 (UI のモード切替等) に吐く NaN / Inf /
//     未初期化メモリ由来の巨大値を processBlock が修復し、爆音がそのまま出力へ直行したり
//     後段プラグインの内部状態を汚染したりしないこと (「VST のボタン操作で爆音バチッ」の回帰テスト)。
//     正常な信号 (±kMaxPluginSample 以内) はビット単位で不変であること。
// (2) レイテンシ変更通知: プラグインの setLatencySamples (ルックアヘッド切替等) が
//     onLatencyChanged としてメッセージスレッドへ届くこと (PDC 再構築の配線の土台)。
//     レイテンシ以外の変更では発火せず、チェーンから取り出したプラグインからは届かないこと。
//
// 依存: PluginChain.cpp (リンク済み)。実プラグインの代わりに最小スタブを使う
// (PluginActionsTests の FakePlugin と同じ作法・デバイス/スキャン不要)。

#include <JuceHeader.h>
#include <cmath>
#include "../Source/VST/PluginChain.h"
#include "../Source/Edit/PluginActions.h"
#include "../Source/Audio/builtin/BuiltInEQ.h"

namespace
{

// 最小の AudioPluginInstance スタブ基底 (stereo I/O)
class ChainFakePluginBase : public juce::AudioPluginInstance
{
public:
    ChainFakePluginBase()
        : juce::AudioPluginInstance(BusesProperties()
              .withInput ("In",  juce::AudioChannelSet::stereo())
              .withOutput("Out", juce::AudioChannelSet::stereo())) {}

    const juce::String getName() const override            { return "ChainFake"; }
    void prepareToPlay(double, int) override               {}
    void releaseResources() override                       {}
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override {}
    using juce::AudioProcessor::processBlock;
    double getTailLengthSeconds() const override           { return 0.0; }
    bool acceptsMidi() const override                      { return false; }
    bool producesMidi() const override                     { return false; }
    juce::AudioProcessorEditor* createEditor() override    { return nullptr; }
    bool hasEditor() const override                        { return false; }
    int getNumPrograms() override                          { return 1; }
    int getCurrentProgram() override                       { return 0; }
    void setCurrentProgram(int) override                   {}
    const juce::String getProgramName(int) override        { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override  {}
    void setStateInformation(const void*, int) override    {}
    void fillInPluginDescription(juce::PluginDescription& d) const override { d.name = getName(); }

    // protected の setLatencySamples をテストから叩けるように公開する
    void reportLatency(int samples) { setLatencySamples(samples); }
};

// 全サンプルを固定値で上書きする (NaN / Inf / 巨大値 = 再構成中のゴミ出力を模す)
class FillFakePlugin : public ChainFakePluginBase
{
public:
    explicit FillFakePlugin(float v) : fillValue(v) {}
    float fillValue;
    void processBlock(juce::AudioBuffer<float>& b, juce::MidiBuffer&) override
    {
        for (int ch = 0; ch < b.getNumChannels(); ++ch)
        {
            float* d = b.getWritePointer(ch);
            for (int i = 0; i < b.getNumSamples(); ++i)
                d[i] = fillValue;
        }
    }
};

// 自分に入ってきた信号を記録する (前段のサニタイズが効いているかの観測用)。信号は素通し
class CaptureFakePlugin : public ChainFakePluginBase
{
public:
    float seenMaxAbs { 0.0f };
    bool  seenNonFinite { false };
    void processBlock(juce::AudioBuffer<float>& b, juce::MidiBuffer&) override
    {
        for (int ch = 0; ch < b.getNumChannels(); ++ch)
        {
            const float* d = b.getReadPointer(ch);
            for (int i = 0; i < b.getNumSamples(); ++i)
            {
                if (! std::isfinite(d[i])) seenNonFinite = true;
                else seenMaxAbs = juce::jmax(seenMaxAbs, std::abs(d[i]));
            }
        }
    }
};

// 指定した所で例外を投げる。それ以外は 2 倍にする。設定は文字列 1 つ
class ThrowingFakePlugin : public ChainFakePluginBase
{
public:
    enum { inPrepare = 1, inProcess = 2, inRelease = 4, inState = 8 };
    explicit ThrowingFakePlugin(int whereIn = 0) : where(whereIn) {}
    std::atomic<int> where;
    int processed { 0 }, prepared { 0 };
    juce::String state;
    void check(int w) const { if ((where.load() & w) != 0) throw std::runtime_error("plugin bug"); }
    void prepareToPlay(double, int) override { check(inPrepare); ++prepared; }
    void releaseResources() override         { check(inRelease); }
    void processBlock(juce::AudioBuffer<float>& b, juce::MidiBuffer&) override
    {
        ++processed;
        b.applyGain(2.0f);
        if ((where.load() & inProcess) != 0) { b.applyGain(1000.0f); throw 42; }   // std::exception でないものも投げる
    }
    void getStateInformation(juce::MemoryBlock& m) override
    { m.append("half", 4); check(inState); m.replaceAll(state.toRawUTF8(), state.getNumBytesAsUTF8()); }
};

// 画面側のつまみと、音の処理側の値を別に持つプラグイン (VST3 の多くがこの作り)。
// つまみの値は processBlock で初めて音の処理側へ届き、保存されるのは音の処理側の値
class SplitFakePlugin : public ChainFakePluginBase
{
public:
    SplitFakePlugin()
    {
        addHostedParameter(std::make_unique<Knob>());
        addHostedParameter(std::make_unique<Knob>());
    }
    void processBlock(juce::AudioBuffer<float>& b, juce::MidiBuffer&) override
    {
        ++blocks; prepared = lastPrepared; samples = b.getNumSamples();
        if (failing) throw std::runtime_error("no");
        inside = getParameters()[0]->getValue();
        if (meter) getParameters()[1]->setValueNotifyingHost(blocks % 2 == 0 ? 0.2f : 0.8f);
        b.applyGain(0.5f);
    }
    void prepareToPlay(double, int) override { lastPrepared = true; }
    void releaseResources() override         { lastPrepared = false; }
    void getStateInformation(juce::MemoryBlock& m) override { m.replaceAll(&inside, sizeof(inside)); }
    void turn(float v) { getParameters()[0]->setValueNotifyingHost(v); }
    static float saved(PluginChain& c, int slot = 0)
    {
        juce::MemoryBlock m; float v = -1.0f;
        if (m.fromBase64Encoding(c.readState(slot)) && m.getSize() == sizeof(v)) m.copyTo(&v, 0, sizeof(v));
        return v;
    }
    int blocks { 0 }, samples { 0 };
    bool prepared { false }, lastPrepared { false }, meter { false }, failing { false };
    float inside { 0.0f };

private:
    struct Knob : juce::AudioPluginInstance::HostedParameter
    {
        std::atomic<float> v { 0.0f };
        float getValue() const override { return v; }
        void setValue(float x) override { v = x; }
        float getDefaultValue() const override { return 0.0f; }
        juce::String getName(int) const override { return "Knob"; }
        juce::String getLabel() const override { return {}; }
        float getValueForText(const juce::String&) const override { return 0.0f; }
        juce::String getParameterID() const override { return "knob"; }
    };
};

// 出力の多い音源。2 番目以降の出力を切られても、すべての出力へ書き込む (切られていれば本物は落ちる)
class ManyOutputsFakePlugin : public juce::AudioPluginInstance
{
public:
    explicit ManyOutputsFakePlugin(bool instrumentIn, int outs) : juce::AudioPluginInstance(buses(outs)), instrument(instrumentIn) {}
    static BusesProperties buses(int outs)
    {
        BusesProperties b;
        b.addBus(true, "In", juce::AudioChannelSet::stereo(), true);
        b.addBus(true, "Side", juce::AudioChannelSet::stereo(), true);
        for (int i = 0; i < outs; ++i) b.addBus(false, "Out" + juce::String(i), juce::AudioChannelSet::stereo(), true);
        return b;
    }
    bool isBusesLayoutSupported(const BusesLayout&) const override { return true; }
    const juce::String getName() const override { return "Many"; }
    void prepareToPlay(double, int) override {}
    void releaseResources() override {}
    void processBlock(juce::AudioBuffer<float>& b, juce::MidiBuffer&) override
    {
        channels = b.getNumChannels(); data = b.getReadPointer(0);
        sideIn = getChannelCountOfBus(true, 1); auxOut = getChannelCountOfBus(false, 1);
        for (int ch = 0; ch < channels; ++ch)
            for (int i = 0; i < b.getNumSamples(); ++i) b.setSample(ch, i, b.getSample(ch, i) + (float) (ch + 1) * 0.1f);
    }
    using juce::AudioProcessor::processBlock;
    double getTailLengthSeconds() const override { return 0.0; }
    bool acceptsMidi() const override { return true; }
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
    void fillInPluginDescription(juce::PluginDescription& d) const override { d.name = getName(); d.isInstrument = instrument; }

    const bool instrument;
    int channels { 0 }, sideIn { -1 }, auxOut { -1 };
    const float* data { nullptr };
};

class PluginChainTests : public juce::UnitTest
{
public:
    PluginChainTests() : juce::UnitTest("PluginChain (safety)") {}

    void runTest() override
    {
        beginTest("user edits: a built-in knob change counts, restoring a saved state does not");
        {
            PluginChain chain;
            auto eq = std::make_unique<BuiltInEQ>();
            juce::MemoryBlock saved;
            eq->setP(BuiltInEQ::MidDb, 4.0f);
            eq->getStateInformation(saved);
            auto restored = std::make_unique<BuiltInEQ>();
            restored->setStateInformation(saved.getData(), (int) saved.getSize());
            auto* p = restored.get();
            chain.addPlugin(std::move(restored));
            expect(! chain.consumeUserEdits(), "loading a project is not an edit");
            p->setP(BuiltInEQ::MidDb, 4.0f);
            expect(! chain.consumeUserEdits(), "setting the same value is not an edit");
            p->setP(BuiltInEQ::MidDb, 6.0f);
            expect(chain.consumeUserEdits(), "a knob change is an edit");
            expect(! chain.consumeUserEdits(), "reported once");
            p->applyPreset(0);
            expect(chain.consumeUserEdits(), "choosing a preset is an edit");
        }

        testNaNIsRepairedToSilence();
        testInfIsRepairedToSilence();
        testHugeValuesAreClamped();
        testCleanSignalIsBitExact();
        testHotButLegitSignalUntouched();
        testDownstreamPluginIsProtected();
        testLatencyChangeNotification();
        testBypassSkipsProcessing();
        testThrowWhileProcessing();
        testThrowWhilePreparing();
        testManyOutputs();
        testKnobsReachTheSavedState();
        testThrowWhileSaving();
        testTroubleTravelsWithUndo();
    }

private:
    static float levelAfter(PluginChain& chain, float in = 0.25f)
    {
        auto b = makeBuffer(in); juce::MidiBuffer m; chain.processBlock(b, m);
        for (int ch = 0; ch < 2; ++ch) for (int i = 0; i < b.getNumSamples(); ++i) if (b.getSample(ch, i) != b.getSample(0, 0)) return -1.0f;
        return b.getSample(0, 0);
    }
    static juce::String decode(const juce::String& b64) { juce::MemoryBlock m; m.fromBase64Encoding(b64); return m.toString(); }

    void testThrowWhileProcessing()
    {
        beginTest("a plugin that throws while processing is stopped, the sound goes on without it");
        PluginChain chain; chain.prepareToPlay(48000.0, 256);
        auto own = std::make_unique<ThrowingFakePlugin>(); auto* p = own.get(); p->reportLatency(300);
        chain.addPlugin(std::move(own)); chain.addPlugin(std::make_unique<ThrowingFakePlugin>());
        expectEquals(levelAfter(chain), 1.0f); expectEquals(chain.getTotalLatencySamples(), 300);
        expect(! chain.isFailed(0) && ! chain.takeFailures().changed);
        const int before = PluginGuard::changes.load();
        p->where = ThrowingFakePlugin::inProcess;
        expectEquals(levelAfter(chain), 0.0f, "the broken block is silence, not half a result");
        expectEquals(levelAfter(chain), 0.5f, "then only the other one works"); expectEquals(p->processed, 2, "not called again");
        expect(chain.isFailed(0) && ! chain.isFailed(1)); expectEquals(chain.getTotalLatencySamples(), 0, "its delay is gone too");
        expectEquals(PluginGuard::changes.load(), before + 1, "announced once");
        auto f = chain.takeFailures(); expect(f.changed && f.audio.size() == 1 && f.state.isEmpty());
        f = chain.takeFailures(); expect(! f.changed && f.audio.isEmpty(), "told once");

        beginTest("a stopped plugin stays stopped until bypass is turned on and off");
        chain.prepareToPlay(44100.0, 128); chain.setOfflineRenderMode(true, 44100.0, 128); chain.setOfflineRenderMode(false, 44100.0, 128);
        expectEquals(levelAfter(chain), 0.5f); chain.setBypassed(0, false); expect(chain.isFailed(0), "no change of the switch, no new try");
        p->where = 0; const int prepared = p->prepared;
        chain.setBypassed(0, true); expect(chain.isFailed(0)); chain.setBypassed(0, false);
        expect(! chain.isFailed(0)); expectEquals(p->prepared, prepared + 1, "prepared before it is used again");
        expectEquals(levelAfter(chain), 1.0f); expectEquals(chain.getTotalLatencySamples(), 300);
        f = chain.takeFailures(); expect(f.changed && f.audio.isEmpty(), "the slot is redrawn without a notice");
        p->where = ThrowingFakePlugin::inProcess; levelAfter(chain); expectEquals(chain.takeFailures().audio.size(), 1, "a new failure is told again");
    }

    void testThrowWhilePreparing()
    {
        beginTest("a plugin that throws while it is prepared is not used, and is tried again next time");
        for (const bool readyFirst : { true, false })
        {
            PluginChain chain; if (readyFirst) chain.prepareToPlay(192000.0, 256);
            auto own = std::make_unique<ThrowingFakePlugin>(ThrowingFakePlugin::inPrepare); auto* p = own.get();
            chain.insertPluginAt(2, std::move(own)); if (! readyFirst) chain.prepareToPlay(192000.0, 256);
            expect(chain.isFailed(2) && chain.getPlugin(2) == p); expectEquals(levelAfter(chain), 0.25f); expectEquals(p->processed, 0);
            expectEquals(chain.takeFailures().audio.size(), 1);
            chain.prepareToPlay(96000.0, 256); expect(chain.takeFailures().audio.isEmpty(), "the same trouble is not told twice");
            p->where = 0; chain.prepareToPlay(48000.0, 256);
            expect(! chain.isFailed(2)); expectEquals(levelAfter(chain), 0.5f);
        }

        beginTest("a plugin that throws while it is released does no harm");
        {
            PluginChain chain; chain.prepareToPlay(48000.0, 256);
            chain.addPlugin(std::make_unique<ThrowingFakePlugin>(ThrowingFakePlugin::inRelease));
            expectEquals(levelAfter(chain), 0.5f); chain.prepareToPlay(44100.0, 256); expectEquals(levelAfter(chain), 0.5f);
            chain.releaseResources(); chain.prepareToPlay(48000.0, 256);
            chain.insertPluginAt(0, std::make_unique<ThrowingFakePlugin>(ThrowingFakePlugin::inRelease)); expectEquals(levelAfter(chain), 0.5f);
            auto out = chain.extractPlugin(0); expect(out != nullptr); chain.addPlugin(std::move(out)); chain.removePlugin(0);
            chain.addPlugin(std::make_unique<ThrowingFakePlugin>(ThrowingFakePlugin::inRelease));
        }
    }

    void testManyOutputs()
    {
        for (const bool instrument : { true, false })
            for (const int outs : { 2, 16 })
                for (const bool preparedFirst : { true, false })
                {
                    beginTest(juce::String(instrument ? "an instrument" : "an effect") + " with " + juce::String(outs) + " stereo outputs, " + (preparedFirst ? "added while ready" : "prepared later"));
                    PluginChain c;
                    if (preparedFirst) c.prepareToPlay(48000.0, 128);
                    auto p = std::make_unique<ManyOutputsFakePlugin>(instrument, outs);
                    auto* raw = p.get();
                    c.insertPluginAt(0, std::move(p));
                    c.insertPluginAt(1, std::make_unique<ChainFakePluginBase>());
                    if (! preparedFirst) c.prepareToPlay(48000.0, 128);
                    juce::AudioBuffer<float> b(2, 128); juce::MidiBuffer m;
                    const float* before = nullptr;
                    for (const int n : { 128, 37, 128 })
                    {
                        b.setSize(2, n, false, true, true); b.clear(); b.setSample(1, 5, 0.25f);
                        c.processBlock(b, m);
                        expectEquals(b.getNumChannels(), 2, "the caller's buffer keeps two channels");
                        expectWithinAbsoluteError(b.getSample(0, n - 1), 0.1f, 1.0e-6f);
                        expectWithinAbsoluteError(b.getSample(1, 5), 0.45f, 1.0e-6f, "the input goes in and the main output comes back");
                        expect(before == nullptr || ! instrument || raw->data == before, "no new buffer while playing");
                        before = raw->data;
                    }
                    expectEquals(raw->sideIn, 0, "side inputs are off");
                    expectEquals(raw->auxOut, instrument ? 2 : 0, "extra outputs stay on only for instruments");
                    expectEquals(raw->channels, instrument ? outs * 2 : 2);
                }
    }

    void testKnobsReachTheSavedState()
    {
        auto put = [](PluginChain& c, int slot) { auto p = std::make_unique<SplitFakePlugin>(); auto* raw = p.get(); c.insertPluginAt(slot, std::move(p)); return raw; };
        auto play = [](PluginChain& c, int n) { juce::AudioBuffer<float> b(2, 256); juce::MidiBuffer m; for (int i = 0; i < n; ++i) { b.clear(); c.processBlock(b, m); } };

        beginTest("a knob turned while no sound is processed is saved");
        for (const bool ready : { true, false })
            for (const bool bypassed : { false, true })
            {
                PluginChain c;
                if (ready) c.prepareToPlay(44100.0, 256);
                auto* p = put(c, 0);
                c.setBypassed(0, bypassed);
                expectEquals(SplitFakePlugin::saved(c), 0.0f);
                expectEquals(p->blocks, 0, "nothing was turned, so nothing is processed");
                p->turn(0.7f);
                expectEquals(SplitFakePlugin::saved(c), 0.7f);
                expectEquals(p->blocks, 1);
                expect(p->prepared, "prepared before it is processed");
                expectEquals(p->samples, ready ? 256 : 512);
                expect(p->lastPrepared == ready, "left as it was");
                expect(c.isBypassed(0) == bypassed);
                SplitFakePlugin::saved(c);
                expectEquals(p->blocks, 1, "only once per change");
            }

        beginTest("no extra block for a knob that was already heard");
        {
            PluginChain c; c.prepareToPlay(44100.0, 256);
            auto* p = put(c, 0); auto* q = put(c, 1);
            c.setBypassed(1, true);
            p->turn(0.4f); q->turn(0.6f);
            play(c, 3);
            expectEquals(SplitFakePlugin::saved(c, 0), 0.4f);
            expectEquals(p->blocks, 3);
            expectEquals(SplitFakePlugin::saved(c, 1), 0.6f, "the bypassed one was not heard");
            expectEquals(q->blocks, 1);
        }

        beginTest("a meter that moves while playing does not count as a knob");
        {
            PluginChain c; c.prepareToPlay(44100.0, 256);
            auto* p = put(c, 0); p->meter = true;
            play(c, 4);
            SplitFakePlugin::saved(c); SplitFakePlugin::saved(c);
            expectEquals(p->blocks, 4);
        }

        beginTest("while playing on another thread, saving waits for the next block instead of adding one");
        {
            PluginChain c; c.prepareToPlay(44100.0, 256);
            auto* p = put(c, 0);
            std::atomic<bool> stop { false }; std::atomic<int> played { 0 };
            std::thread t([&] { while (! stop) { play(c, 1); ++played; std::this_thread::sleep_for(std::chrono::milliseconds(1)); } });
            while (played.load() == 0) std::this_thread::yield();
            int wrong = 0;
            for (int i = 1; i <= 40; ++i) { const float v = (float) i / 50.0f; p->turn(v); wrong += juce::exactlyEqual(SplitFakePlugin::saved(c), v) ? 0 : 1; }
            stop = true; t.join();
            expectEquals(wrong, 0);
            expect(p->blocks - played.load() <= 2, "extra blocks " + juce::String(p->blocks - played.load()));
        }

        beginTest("a plugin that throws while the knob is delivered still saves what it has");
        {
            PluginChain c; c.prepareToPlay(44100.0, 256);
            auto* p = put(c, 0);
            p->turn(0.3f); play(c, 1);
            p->failing = true; p->turn(0.9f);
            expectEquals(SplitFakePlugin::saved(c), 0.3f);
            expect(! c.isFailed(0), "saving does not stop the plugin");
            p->failing = false;
            expectEquals(SplitFakePlugin::saved(c), 0.9f, "tried again at the next save");
        }

        beginTest("a knob turned just before the plugin moves to another track is saved there");
        {
            PluginChain c, d; c.prepareToPlay(44100.0, 256); d.prepareToPlay(44100.0, 256);
            auto* p = put(c, 0);
            for (int i = 0; i < 3; ++i) put(d, 1 + i)->turn(0.1f);
            p->turn(0.55f);
            d.put(0, c.take(0));
            expectEquals(SplitFakePlugin::saved(d), 0.55f);
        }
    }

    void testThrowWhileSaving()
    {
        beginTest("a plugin that throws while it is saved keeps the settings read last");
        PluginChain chain; chain.prepareToPlay(48000.0, 512);
        auto own = std::make_unique<ThrowingFakePlugin>(ThrowingFakePlugin::inState); auto* p = own.get(); p->state = "one";
        chain.insertPluginAt(1, std::move(own));
        expectEquals(chain.readState(1), juce::String(), "nothing known yet, and no half-written data");
        expectEquals(chain.takeFailures().state.size(), 1); chain.readState(1); expect(chain.takeFailures().state.isEmpty(), "told once");
        chain.rememberState(1, juce::MemoryBlock("saved", 5).toBase64Encoding());
        expectEquals(decode(chain.readState(1)), juce::String("saved"), "the settings from the file");
        p->where = 0; expectEquals(decode(chain.readState(1)), juce::String("one"));
        p->where = ThrowingFakePlugin::inState; p->state = "two";
        expectEquals(decode(chain.readState(1)), juce::String("one")); expectEquals(chain.takeFailures().state.size(), 1, "a new failure is told again");
        expect(! chain.isFailed(1), "its sound goes on"); expectEquals(levelAfter(chain), 0.5f);
        chain.swapSlots(1, 4); expectEquals(decode(chain.readState(4)), juce::String("one"), "goes along when the order changes");
        expectEquals(chain.readState(1) + chain.readState(-1) + chain.readState(99), juce::String());
    }

    void testTroubleTravelsWithUndo()
    {
        using namespace EditActions;
        beginTest("the settings read last go along with undo and with a move to another track");
        PluginChain a, b;
        auto own = std::make_unique<ThrowingFakePlugin>(); auto* p = own.get(); p->state = "mine";
        a.put(0, { std::move(own), true, {} }); a.readState(0); p->where = ThrowingFakePlugin::inState;
        const auto inA = [&] { return &a; }; const auto inB = [&] { return &b; };
        const auto is = [&](PluginChain& c, int slot, const char* when)
        { expect(c.getPlugin(slot) == p && c.isBypassed(slot), when); expectEquals(decode(c.readState(slot)), juce::String("mine"), when); };

        PluginMoveAction move(inA, 0, inB, 3, {}, {});
        expect(move.perform()); is(b, 3, "moved"); expect(move.undo()); is(a, 0, "moved back");
        PluginSlotAction remove(inA, 0, nullptr, {}, {});
        for (int i = 0; i < 2; ++i) { expect(remove.perform()); expect(a.getPlugin(0) == nullptr); expect(remove.undo()); is(a, 0, "deleted and undone"); }
        PluginSlotAction replace(inA, 0, std::make_unique<ThrowingFakePlugin>(), {}, {});
        expect(replace.perform()); expect(a.getPlugin(0) != p && ! a.isBypassed(0)); expect(replace.undo()); is(a, 0, "replaced and undone");
        PluginMoveAction onto(inB, 0, inA, 0, {}, {}); b.addPlugin(std::make_unique<ThrowingFakePlugin>());
        expect(onto.perform()); expect(a.getPlugin(0) != p); expect(onto.undo()); is(a, 0, "covered by another one and undone");
    }

    static juce::AudioBuffer<float> makeBuffer(float value, int numSamples = 256)
    {
        juce::AudioBuffer<float> b(2, numSamples);
        for (int ch = 0; ch < 2; ++ch)
        {
            float* d = b.getWritePointer(ch);
            for (int i = 0; i < numSamples; ++i)
                d[i] = value;
        }
        return b;
    }

    // バイパスの基本動作: バイパス中のプラグインは processBlock で叩かれず信号が素通りし、
    // 解除すると再び処理される (チップ左のバイパススイッチ / Cmd+クリックの土台)
    void testBypassSkipsProcessing()
    {
        beginTest("Bypassed plugin is skipped; un-bypass processes again");
        PluginChain chain; chain.prepareToPlay(48000.0, 512);
        chain.addPlugin(std::make_unique<FillFakePlugin>(0.75f));

        {
            auto buf = makeBuffer(0.25f);
            juce::MidiBuffer midi;
            chain.processBlock(buf, midi);
            expectEquals(buf.getSample(0, 0), 0.75f, "active plugin processes the block");
        }

        chain.setBypassed(0, true);
        expect(chain.isBypassed(0), "bypass flag is set");
        {
            auto buf = makeBuffer(0.25f);
            juce::MidiBuffer midi;
            chain.processBlock(buf, midi);
            bool untouched = true;
            for (int ch = 0; ch < buf.getNumChannels(); ++ch)
            {
                const float* d = buf.getReadPointer(ch);
                for (int i = 0; i < buf.getNumSamples(); ++i)
                    untouched = untouched && (d[i] == 0.25f);
            }
            expect(untouched, "bypassed plugin leaves the signal bit-exact");
        }

        chain.setBypassed(0, false);
        expect(!chain.isBypassed(0), "bypass flag is cleared");
        {
            auto buf = makeBuffer(0.25f);
            juce::MidiBuffer midi;
            chain.processBlock(buf, midi);
            expectEquals(buf.getSample(0, 0), 0.75f, "un-bypassed plugin processes again");
        }
    }

    void testNaNIsRepairedToSilence()
    {
        beginTest("NaN output is repaired to silence");
        PluginChain chain; chain.prepareToPlay(48000.0, 512);
        chain.addPlugin(std::make_unique<FillFakePlugin>(std::numeric_limits<float>::quiet_NaN()));

        auto buf = makeBuffer(0.25f);
        juce::MidiBuffer midi;
        chain.processBlock(buf, midi);

        bool allZero = true;
        for (int ch = 0; ch < buf.getNumChannels(); ++ch)
        {
            const float* d = buf.getReadPointer(ch);
            for (int i = 0; i < buf.getNumSamples(); ++i)
                allZero = allZero && (d[i] == 0.0f);
        }
        expect(allZero, "NaN block must become silence (0), not reach the output");
    }

    void testInfIsRepairedToSilence()
    {
        beginTest("Inf output is repaired to silence");
        PluginChain chain; chain.prepareToPlay(48000.0, 512);
        chain.addPlugin(std::make_unique<FillFakePlugin>(std::numeric_limits<float>::infinity()));

        auto buf = makeBuffer(0.25f);
        juce::MidiBuffer midi;
        chain.processBlock(buf, midi);

        bool allZero = true;
        for (int ch = 0; ch < buf.getNumChannels(); ++ch)
        {
            const float* d = buf.getReadPointer(ch);
            for (int i = 0; i < buf.getNumSamples(); ++i)
                allZero = allZero && (d[i] == 0.0f);
        }
        expect(allZero, "Inf block must become silence (0)");
    }

    void testHugeValuesAreClamped()
    {
        beginTest("Huge garbage values are clamped to +/- kMaxPluginSample");
        {
            PluginChain chain; chain.prepareToPlay(48000.0, 512);
            chain.addPlugin(std::make_unique<FillFakePlugin>(1.0e10f));
            auto buf = makeBuffer(0.25f);
            juce::MidiBuffer midi;
            chain.processBlock(buf, midi);
            bool clamped = true;
            for (int ch = 0; ch < 2; ++ch)
            {
                const float* d = buf.getReadPointer(ch);
                for (int i = 0; i < buf.getNumSamples(); ++i)
                    clamped = clamped && (d[i] == PluginChain::kMaxPluginSample);
            }
            expect(clamped, "1e10 must be clamped to +kMaxPluginSample");
        }
        {
            PluginChain chain; chain.prepareToPlay(48000.0, 512);
            chain.addPlugin(std::make_unique<FillFakePlugin>(-1.0e10f));
            auto buf = makeBuffer(0.25f);
            juce::MidiBuffer midi;
            chain.processBlock(buf, midi);
            bool clamped = true;
            for (int ch = 0; ch < 2; ++ch)
            {
                const float* d = buf.getReadPointer(ch);
                for (int i = 0; i < buf.getNumSamples(); ++i)
                    clamped = clamped && (d[i] == -PluginChain::kMaxPluginSample);
            }
            expect(clamped, "-1e10 must be clamped to -kMaxPluginSample (sign preserved)");
        }
    }

    void testCleanSignalIsBitExact()
    {
        beginTest("Clean pass-through signal is bit-exact (guard does not alter it)");
        PluginChain chain; chain.prepareToPlay(48000.0, 512);
        chain.addPlugin(std::make_unique<ChainFakePluginBase>());   // 素通し

        const int n = 256;
        juce::AudioBuffer<float> buf(2, n);
        juce::Random rng(12345);
        juce::AudioBuffer<float> ref(2, n);
        for (int ch = 0; ch < 2; ++ch)
        {
            float* d = buf.getWritePointer(ch);
            float* r = ref.getWritePointer(ch);
            for (int i = 0; i < n; ++i)
                d[i] = r[i] = rng.nextFloat() * 2.0f - 1.0f;   // ±1.0 の通常信号
        }

        juce::MidiBuffer midi;
        chain.processBlock(buf, midi);

        bool identical = true;
        for (int ch = 0; ch < 2; ++ch)
        {
            const float* d = buf.getReadPointer(ch);
            const float* r = ref.getReadPointer(ch);
            for (int i = 0; i < n; ++i)
                identical = identical && (d[i] == r[i]);
        }
        expect(identical, "normal signal must pass bit-exact");
    }

    void testHotButLegitSignalUntouched()
    {
        beginTest("Hot-but-legit inter-plugin signal (below limit) is untouched");
        PluginChain chain; chain.prepareToPlay(48000.0, 512);
        const float hot = PluginChain::kMaxPluginSample - 0.1f;
        chain.addPlugin(std::make_unique<FillFakePlugin>(hot));

        auto buf = makeBuffer(0.25f);
        juce::MidiBuffer midi;
        chain.processBlock(buf, midi);

        bool untouched = true;
        for (int ch = 0; ch < 2; ++ch)
        {
            const float* d = buf.getReadPointer(ch);
            for (int i = 0; i < buf.getNumSamples(); ++i)
                untouched = untouched && (d[i] == hot);
        }
        expect(untouched, "signal just below kMaxPluginSample must not be clamped");
    }

    void testDownstreamPluginIsProtected()
    {
        beginTest("Sanitization happens per plugin: downstream plugin never sees garbage");
        PluginChain chain; chain.prepareToPlay(48000.0, 512);
        chain.addPlugin(std::make_unique<FillFakePlugin>(std::numeric_limits<float>::quiet_NaN()));
        auto capture = std::make_unique<CaptureFakePlugin>();
        auto* cap = capture.get();
        chain.addPlugin(std::move(capture));

        auto buf = makeBuffer(0.25f);
        juce::MidiBuffer midi;
        chain.processBlock(buf, midi);

        expect(! cap->seenNonFinite, "downstream plugin must not receive NaN/Inf");
        expect(cap->seenMaxAbs <= PluginChain::kMaxPluginSample,
               "downstream plugin must not receive over-limit samples");
    }

    void testLatencyChangeNotification()
    {
        beginTest("missing plug-ins are copied to a duplicated chain; free slot search skips them");
        {
            PluginChain src, dst;
            juce::XmlElement x("Plugin");
            x.setAttribute("name", "Gone");
            src.setMissingPlugin(1, x);
            src.setMissingPlugin(3, x);
            dst.insertPluginAt(3, std::make_unique<ChainFakePluginBase>());
            dst.copyMissingPluginsFrom(src);
            expect(dst.getMissingPlugin(1) != nullptr
                   && dst.getMissingPlugin(1)->getStringAttribute("name") == "Gone", "missing plug-in copied");
            expect(dst.getMissingPlugin(3) == nullptr, "an occupied slot keeps its plug-in");
            expectEquals(dst.firstFreeSlotFrom(0), 0);
            expectEquals(dst.firstFreeSlotFrom(1), 2, "skips the kept slot");
            expectEquals(dst.firstFreeSlotFrom(3), 4, "skips the loaded slot");
        }

        beginTest("removeAll empties the chain even with free slots in between");
        {
            PluginChain c;
            c.insertPluginAt(1, std::make_unique<ChainFakePluginBase>());
            c.insertPluginAt(4, std::make_unique<ChainFakePluginBase>());
            c.setMissingPlugin(2, juce::XmlElement("Plugin"));
            c.removeAll();
            expectEquals(c.getNumPlugins(), 0);
            expect(c.getMissingPluginSlots().empty());
        }

        beginTest("setLatencySamples reaches onLatencyChanged on the message thread");
        PluginChain chain;
        auto plugin = std::make_unique<ChainFakePluginBase>();
        auto* p = plugin.get();
        chain.addPlugin(std::move(plugin));

        int notified = 0;
        chain.onLatencyChanged = [&notified] { ++notified; };

        // レイテンシ変更 → AsyncUpdater 経由でメッセージスレッドに届く
        p->reportLatency(64);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(80);
        expectEquals(notified, 1, "latency change must notify once");

        // レイテンシ以外の変更 (プログラム切替等) では発火しない
        p->updateHostDisplay(juce::AudioProcessorListener::ChangeDetails().withProgramChanged(true));
        juce::MessageManager::getInstance()->runDispatchLoopUntil(80);
        expectEquals(notified, 1, "non-latency change must not notify");

        // チェーンから取り出したプラグイン (D&D 移動でチェーンを離れた状態) からは届かない
        auto taken = chain.extractPlugin(0);
        expect(taken != nullptr, "extractPlugin must return the instance");
        // 遅れのあるプラグインが抜けたので、チェーンの遅れが変わったことは 1 回知らされる
        juce::MessageManager::getInstance()->runDispatchLoopUntil(80);
        expectEquals(notified, 2, "removing a plugin with latency must notify");
        static_cast<ChainFakePluginBase*>(taken.get())->reportLatency(128);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(80);
        expectEquals(notified, 2, "extracted plugin must no longer notify this chain");

        // 挿した時も同じ (挿す前から遅れを持つプラグイン)。遅れの無いものでは知らせない
        chain.insertPluginAt(0, std::move(taken));
        juce::MessageManager::getInstance()->runDispatchLoopUntil(80);
        expectEquals(notified, 3, "inserting a plugin with latency must notify");
        chain.insertPluginAt(1, std::make_unique<ChainFakePluginBase>());
        juce::MessageManager::getInstance()->runDispatchLoopUntil(80);
        expectEquals(notified, 3, "inserting a plugin without latency must not notify");
    }
};

static PluginChainTests pluginChainTests;

} // namespace
