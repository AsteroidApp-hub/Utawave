// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 配信ミラー出力の「機器の側」のテスト (StreamMirrorOutput)。仮の機器を、抜き差し・応答しない・
// 開けない・対応するサンプリングレートが違う などの状態にして、音が正しく届くか、止まっても自動で戻るかを見る。
// でたらめな順番のテスト: UTAWAVE_MIRROR_SEEDS=開始,個数

#include <JuceHeader.h>
#include "../Source/Audio/AudioEngine.h"
#include "../Source/Audio/StreamMirrorOutput.h"
#include "../Source/Localisation.h"

namespace
{
// 機器の世界 (つながっている機器と、その状態)
struct World
{
    struct Spec { juce::String name; juce::Array<double> rates { 48000.0 }; int channels { 2 }; bool canCreate { true }, canOpen { true }; };
    std::vector<Spec> specs;
    std::vector<class MirrorDevice*> alive;
    juce::Array<juce::AudioIODeviceType::Listener*> listeners;   // 使われている種類 1 つ分
    int typesAlive { 0 }, opened { 0 };
    bool wrongUse { false };           // 閉じた機器へ音を渡すなど

    static World& get() { static World w; return w; }
    Spec* find(const juce::String& n) { for (auto& s : specs) if (s.name == n) return &s; return nullptr; }
    class MirrorDevice* open();
};

class MirrorDevice : public juce::AudioIODevice
{
public:
    explicit MirrorDevice(const World::Spec& s) : AudioIODevice(s.name, "Mirror Test"), spec(s) { World::get().alive.push_back(this); }
    ~MirrorDevice() override { auto& v = World::get().alive; v.erase(std::remove(v.begin(), v.end(), this), v.end()); if (isOpened) World::get().wrongUse = true; }
    juce::StringArray getOutputChannelNames() override { juce::StringArray n; for (int i = 0; i < spec.channels; ++i) n.add(juce::String(i + 1)); return n; }
    juce::StringArray getInputChannelNames() override { return {}; }
    juce::Array<double> getAvailableSampleRates() override { return spec.rates; }
    juce::Array<int> getAvailableBufferSizes() override { return { 480 }; }
    int getDefaultBufferSize() override { return 480; }
    juce::String open(const juce::BigInteger& in, const juce::BigInteger& out, double r, int) override
    {
        if (auto* s = World::get().find(getName()); s == nullptr || ! s->canOpen) return "in use";
        if (! in.isZero() || out.countNumberOfSetBits() != 2) World::get().wrongUse = true;
        rate = r; isOpened = true; ++World::get().opened; return {};
    }
    void close() override { stop(); isOpened = false; }
    bool isOpen() override { return isOpened; }
    void start(juce::AudioIODeviceCallback* c) override { if (! isOpened) World::get().wrongUse = true; c->audioDeviceAboutToStart(this); callback = c; }
    void stop() override { if (auto* c = std::exchange(callback, nullptr)) c->audioDeviceStopped(); }
    bool isPlaying() override { return true; }   // 本物は、抜けた後も「再生中」と答えることがある
    juce::String getLastError() override { return {}; }
    int getCurrentBufferSizeSamples() override { return 480; }
    double getCurrentSampleRate() override { return rate; }
    int getCurrentBitDepth() override { return 32; }
    juce::BigInteger getActiveOutputChannels() const override { juce::BigInteger b; b.setRange(0, juce::jmin(2, spec.channels), true); return b; }
    juce::BigInteger getActiveInputChannels() const override { return {}; }
    int getOutputLatencyInSamples() override { return 0; }
    int getInputLatencyInSamples() override { return 0; }

    // 音を 1 ブロック取りに行く。抜けた・応答しない機器は取りに行かない
    juce::AudioBuffer<float> pull(int num = 480)
    {
        juce::AudioBuffer<float> b(spec.channels, num);
        for (int ch = 0; ch < b.getNumChannels(); ++ch) juce::FloatVectorOperations::fill(b.getWritePointer(ch), 9.0f, num);   // 書かれなければ分かる値
        if (callback != nullptr) callback->audioDeviceIOCallbackWithContext(nullptr, 0, b.getArrayOfWritePointers(), spec.channels, num, {});
        return b;
    }
    const World::Spec spec;
    double rate { 0.0 };
    bool isOpened { false };
    juce::AudioIODeviceCallback* callback { nullptr };
};
MirrorDevice* World::open() { for (auto* d : alive) if (d->isOpened) return d; return nullptr; }

struct MirrorDeviceType : juce::AudioIODeviceType, private juce::Timer
{
    MirrorDeviceType() : AudioIODeviceType("Mirror Test") { ++World::get().typesAlive; current = this; }
    ~MirrorDeviceType() override { --World::get().typesAlive; if (current == this) current = nullptr; }
    void scanForDevices() override { names.clear(); for (auto& s : World::get().specs) names.add(s.name); }
    juce::StringArray getDeviceNames(bool wantInputs) const override { return wantInputs ? juce::StringArray() : names; }
    int getDefaultDeviceIndex(bool) const override { return 0; }
    int getIndexOfDevice(juce::AudioIODevice*, bool) const override { return -1; }
    bool hasSeparateInputsAndOutputs() const override { return true; }
    juce::AudioIODevice* createDevice(const juce::String& out, const juce::String&) override
    {
        auto* s = World::get().find(out);
        return s != nullptr && s->canCreate ? new MirrorDevice(*s) : nullptr;
    }
    void timerCallback() override {}
    // 機器の一覧が変わったと OS が知らせる
    static void tell() { if (current != nullptr) { current->scanForDevices(); current->callDeviceChangeListeners(); } }
    juce::StringArray names;
    static inline MirrorDeviceType* current { nullptr };
};

// エンジンの出力を一定の値にする: 入力 0.25 のモニター返し
struct Scene
{
    struct MainDevice : MirrorDevice { explicit MainDevice(double r) : MirrorDevice(World::Spec { "main", { r } }) { rate = r; } };
    AudioEngine engine;
    std::unique_ptr<MainDevice> main;
    int lost { 0 }, resumed { 0 };
    StreamMirrorOutput mirror { 15 };

    explicit Scene(double rate = 48000.0)
    {
        World::get() = {};
        StreamMirrorOutput::deviceTypeForTests() = [] { return std::make_unique<MirrorDeviceType>(); };
        setRate(rate);
        engine.setInputMonitoringActive(true);
        mirror.onLost = [this] { ++lost; }; mirror.onResumed = [this] { ++resumed; };
    }
    ~Scene()
    {
        mirror.stop(engine);
        main.reset();
        StreamMirrorOutput::deviceTypeForTests() = {};
    }
    void setRate(double r)
    {
        main = std::make_unique<MainDevice>(r);
        World::get().alive.pop_back();   // メインの機器は数えない
        engine.audioDeviceAboutToStart(main.get());
    }
    void mainBlock()
    {
        float in[480], l[480], r[480];
        std::fill(in, in + 480, 0.25f);
        const float* ins[] { in, in }; float* outs[] { l, r };
        engine.audioDeviceIOCallbackWithContext(ins, 2, outs, 2, 480, {});
    }
    // 両方の機器を n ブロック進める。最後のブロックでミラーに出た音を返す
    juce::AudioBuffer<float> run(int n = 80)
    {
        juce::AudioBuffer<float> b;
        double ahead = 0.0;   // メインの機器がミラーの機器より先に進んでいる秒数
        for (int i = 0; i < n; ++i)
        {
            mainBlock();
            ahead += 480.0 / main->rate;
            if (auto* d = World::get().open())
                for (; ahead >= 480.0 / d->rate; ahead -= 480.0 / d->rate) b = d->pull();
        }
        return b;
    }
    bool sounds()
    {
        const auto b = run();
        bool ok = b.getNumChannels() > 0;
        for (int ch = 0; ch < b.getNumChannels(); ++ch)
            for (int i = 0; i < b.getNumSamples(); ++i) ok = ok && std::abs(b.getSample(ch, i) - (ch < 2 ? 0.25f : 0.0f)) < 1.0e-4f;
        return ok;
    }
};
// 機器が音を取り続けている間にタイマーを回す
void pump(int ms) { const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) ms;
    while (juce::Time::getMillisecondCounter() < end) { if (auto* d = World::get().open(); d != nullptr && World::get().find(d->getName()) != nullptr) d->pull(48); juce::MessageManager::getInstance()->runDispatchLoopUntil(3); } }
void pumpSilent(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

class StreamMirrorDeviceTests : public juce::UnitTest
{
public:
    StreamMirrorDeviceTests() : juce::UnitTest("StreamMirror devices") {}
    using Spec = World::Spec;

    void runTest() override
    {
        auto& w = World::get();

        beginTest("choosing a device: sound arrives; a missing or unusable one gives a reason and does not disturb the main output");
        {
            Scene s;
            expect(s.mirror.start("A", s.engine).isNotEmpty() && ! s.mirror.isRunning(), "no devices at all");
            w.specs = { Spec { "A" }, Spec { "Busy", { 48000.0 }, 2, true, false }, Spec { "Broken", { 48000.0 }, 2, false, true } };
            for (auto* n : { "", "Gone", "Busy", "Broken" })
            {
                const auto e = s.mirror.start(n, s.engine);
                expect(e.isNotEmpty() && ! s.mirror.isRunning() && s.mirror.getActiveDeviceName().isEmpty(), juce::String("refused: ") + n);
                for (int i = 0; i < 5; ++i) s.mainBlock();
            }
            expectEquals(s.mirror.start("A", s.engine), juce::String());
            expect(s.mirror.isRunning() && s.mirror.getActiveDeviceName() == "A" && s.sounds(), "the final sound arrives");
            expectEquals((int) w.alive.size(), 1, "devices that failed are gone");
            s.mirror.stop(s.engine);
            expect(! s.mirror.isRunning() && w.alive.empty() && w.typesAlive == 0);
            pump(60);
            expectEquals(s.lost + s.resumed, 0, "stopping by choice is not a loss");
        }

        beginTest("sampling rates and channels: same rate first, then 48k, 44.1k, whatever there is");
        {
            struct Case { double main; juce::Array<double> has; double want; };
            for (auto& c : { Case { 96000.0, { 44100.0, 48000.0, 96000.0 }, 96000.0 }, Case { 96000.0, { 44100.0, 48000.0 }, 48000.0 },
                             Case { 48000.0, { 32000.0, 44100.0 }, 44100.0 }, Case { 48000.0, { 32000.0 }, 32000.0 }, Case { 44100.0, {}, 48000.0 } })
                for (int channels : { 2, 1, 8 })
                {
                    Scene s(c.main);
                    w.specs = { Spec { "A", c.has, channels } };
                    expectEquals(s.mirror.start("A", s.engine), juce::String());
                    expectEquals(w.open()->rate, c.want);
                    expect(s.sounds(), "sound at " + juce::String(c.want) + " with " + juce::String(channels) + " channels");
                }
        }

        beginTest("the main output changes its rate or restarts: the mirror goes on");
        {
            Scene s;
            w.specs = { Spec { "A" } };
            s.mirror.start("A", s.engine);
            expect(s.sounds());
            for (double r : { 44100.0, 96000.0, 48000.0 }) { s.setRate(r); expect(s.sounds(), "after changing to " + juce::String(r)); }
            expectEquals(s.lost, 0);
        }

        beginTest("unplugged in the middle: said once, main output goes on, resumes by itself when plugged in again");
        {
            Scene s;
            w.specs = { Spec { "A" }, Spec { "B" } };
            s.mirror.start("A", s.engine);
            for (int round = 0; round < 3; ++round)
            {
                expect(s.sounds());
                w.specs = { Spec { "B" } };
                MirrorDeviceType::tell(); MirrorDeviceType::tell();
                expect(! s.mirror.isRunning() && s.lost == round + 1, "lost, told once");
                s.run(5); pumpSilent(80);
                expect(! s.mirror.isRunning() && s.lost == round + 1 && s.resumed == round, "waits; does not take another device");
                w.specs.push_back(Spec { "A" });
                MirrorDeviceType::tell();
                expect(s.mirror.isRunning() && s.resumed == round + 1, "back by itself");
                pump(60);
            }
            w.specs = { Spec { "A" } };   // 関係のない機器が抜ける
            MirrorDeviceType::tell(); pump(60);
            expect(s.sounds() && s.lost == 3, "another device does not matter");
        }

        beginTest("a device that stops asking for sound without a word is opened again");
        {
            Scene s;
            w.specs = { Spec { "A" } };
            s.mirror.start("A", s.engine);
            expect(s.sounds());
            pump(150);
            expect(s.lost == 0 && w.opened == 1, "a working device is left alone");
            for (int i = 0; i < 60 && s.lost == 0; ++i) pumpSilent(10);   // 応答しない
            expectEquals(s.lost, 1, "noticed");
            pump(80);
            expect(s.mirror.isRunning() && s.resumed == 1 && s.sounds(), "opened again");
        }

        beginTest("not ready right after plugging in: tried again until it opens; nothing at start-up either");
        {
            Scene s;
            expect(s.mirror.start("A", s.engine).isNotEmpty(), "not connected at start-up");
            pumpSilent(100);
            w.specs = { Spec { "A", { 48000.0 }, 2, true, false } };
            MirrorDeviceType::tell();
            pumpSilent(60);
            expect(! s.mirror.isRunning() && s.resumed == 0, "listed but cannot be opened yet");
            w.find("A")->canOpen = true;
            pump(80);
            expect(s.mirror.isRunning() && s.resumed == 1 && s.lost == 0 && s.sounds(), "starts as soon as it can");
        }

        beginTest("turned off or changed while the device is away: does not come back on its own");
        {
            Scene s;
            w.specs = { Spec { "A" }, Spec { "B" } };
            s.mirror.start("A", s.engine);
            w.specs = { Spec { "B" } }; MirrorDeviceType::tell();
            expectEquals(s.mirror.start("B", s.engine), juce::String());
            w.specs = { Spec { "A" }, Spec { "B" } }; MirrorDeviceType::tell(); pump(60);
            expectEquals(s.mirror.getActiveDeviceName(), juce::String("B"));
            w.specs = { Spec { "A" } }; MirrorDeviceType::tell();
            s.mirror.stop(s.engine);
            w.specs = { Spec { "A" }, Spec { "B" } }; MirrorDeviceType::tell(); pump(60);
            expect(! s.mirror.isRunning() && s.resumed == 0 && w.typesAlive == 0);
        }
        testRandom();
        expect(! w.wrongUse, "devices were used properly");
        w = {};
    }

    // 抜き差し・故障・選び直しをでたらめに続け、毎回「選んだ機器が使える時だけ、その機器で鳴っている」ことを見る
    void testRandom()
    {
        int first = 1, count = 12;
        const auto env = juce::StringArray::fromTokens(juce::SystemStats::getEnvironmentVariable("UTAWAVE_MIRROR_SEEDS", {}), ",", "");
        if (env.size() == 2) { first = env[0].getIntValue(); count = env[1].getIntValue(); }
        beginTest("devices coming and going at random");
        auto& w = World::get();
        for (int seed = first; seed < first + count; ++seed)
        {
            juce::Random r(seed * 7919);
            Scene s;
            juce::String wanted, log;
            const juce::StringArray all { "A", "B", "C" };
            for (int step = 0; step < 40; ++step)
            {
                const auto name = all[r.nextInt(3)];
                switch (r.nextInt(7))
                {
                    case 0: case 1:
                        if (auto* spec = w.find(name)) w.specs.erase(w.specs.begin() + (spec - w.specs.data()));
                        else { Spec n { name }; n.rates = { r.nextBool() ? 48000.0 : 44100.0 }; n.channels = 1 + r.nextInt(4); n.canOpen = r.nextInt(4) != 0; w.specs.push_back(n); }
                        MirrorDeviceType::tell(); log << " plug " << name; break;
                    case 2: if (auto* spec = w.find(name)) { spec->canOpen = ! spec->canOpen; log << " open? " << name; } break;
                    case 3: wanted = name; s.mirror.start(name, s.engine); log << " choose " << name; break;
                    case 4: if (r.nextInt(3) == 0) { wanted.clear(); s.mirror.stop(s.engine); log << " off"; } break;
                    case 5: s.setRate(r.nextBool() ? 44100.0 : 96000.0); log << " main rate"; break;
                    default: pumpSilent(5); log << " wait"; break;
                }
                s.run(3);
                const auto active = s.mirror.getActiveDeviceName();
                if (active.isNotEmpty() && (active != wanted || w.find(active) == nullptr)) { expect(false, "seed " + juce::String(seed) + " plays on the wrong device:" + log); return; }
                if ((int) w.alive.size() != (active.isNotEmpty() ? 1 : 0) || w.typesAlive > 1 || w.wrongUse) { expect(false, "seed " + juce::String(seed) + " leaves devices open:" + log); return; }
            }
            // 最後に全部つないで開けるようにすると、選んであれば必ず鳴る
            w.specs = { Spec { "A" }, Spec { "B" }, Spec { "C" } };
            MirrorDeviceType::tell(); pump(60);
            expect(s.mirror.getActiveDeviceName() == wanted && (wanted.isEmpty() || s.sounds()), "seed " + juce::String(seed) + " ends silent:" + log);
        }
    }
};
static StreamMirrorDeviceTests streamMirrorDeviceTests;
}
