// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — 再生中にオーディオ機器が増減した時のテスト (Mac・手元でだけ動かす)
//
//   UTAWAVE_DEVICE_TEST=1 UTAWAVE_TEST_FILTER="Device changes" UtawaveTests
//
// 本物の CoreAudio に「このテストからだけ見える仮の機器」を作り、再生しながら抜き差しする。
// 音は無音・入力は開かない (マイクの許可を求めない)・設定ファイルは読み書きしない・既定の機器は変えない。
// 旧版 (v1.0.x) で最も多かったクラッシュ (機器の変化を受けて機器を閉じる処理) と同じ流れを通す。

#if defined(__APPLE__)
#include <CoreAudio/CoreAudio.h>   // JUCE より先 (AudioBuffer / Point の名前がぶつかるため)
#endif
#include <JuceHeader.h>
#include "../Source/Audio/AudioEngine.h"
#include "../Source/Audio/StreamMirrorOutput.h"
#include "../Source/Tracks/TrackManager.h"

#if JUCE_MAC

namespace
{

// 既存の出力機器 1 つを中身にした、このプロセス専用の仮の機器
class TemporaryDevice
{
public:
    TemporaryDevice(const juce::String& name, const juce::String& baseUid)
    {
        auto* sub  = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        auto* desc = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        auto* subs = CFArrayCreateMutable(nullptr, 0, &kCFTypeArrayCallBacks);
        set(sub, kAudioSubDeviceUIDKey, baseUid);
        CFArrayAppendValue(subs, sub);
        set(desc, kAudioAggregateDeviceNameKey, name);
        set(desc, kAudioAggregateDeviceUIDKey, juce::Uuid().toString());
        set(desc, "master", baseUid);   // 時計にする機器 (kAudioAggregateDeviceMain/MasterSubDeviceKey)
        const int one = 1;
        auto* n = CFNumberCreate(nullptr, kCFNumberIntType, &one);
        auto* k = juce::String(kAudioAggregateDeviceIsPrivateKey).toCFString();
        CFDictionarySetValue(desc, k, n);
        CFRelease(k); CFRelease(n);
        k = juce::String(kAudioAggregateDeviceSubDeviceListKey).toCFString();
        CFDictionarySetValue(desc, k, subs);
        CFRelease(k);
        if (AudioHardwareCreateAggregateDevice(desc, &id) != noErr) id = kAudioObjectUnknown;
        CFRelease(desc); CFRelease(subs); CFRelease(sub);
    }
    ~TemporaryDevice() { if (isValid()) AudioHardwareDestroyAggregateDevice(id); }
    bool isValid() const { return id != kAudioObjectUnknown; }

    // 中身に使う機器: 仮想機器を優先し (実機に触らない)、無ければ既定の出力
    static juce::String findBaseUid()
    {
        AudioObjectPropertyAddress a { kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal, 0 };
        UInt32 size = 0;
        if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &a, 0, nullptr, &size) != noErr) return {};
        std::vector<AudioDeviceID> ids(size / sizeof(AudioDeviceID));
        AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, nullptr, &size, ids.data());
        for (auto d : ids)
        {
            UInt32 transport = 0, s = sizeof(transport);
            AudioObjectPropertyAddress t { kAudioDevicePropertyTransportType, kAudioObjectPropertyScopeGlobal, 0 };
            AudioObjectGetPropertyData(d, &t, 0, nullptr, &s, &transport);
            AudioObjectPropertyAddress o { kAudioDevicePropertyStreams, kAudioObjectPropertyScopeOutput, 0 };
            s = 0;
            AudioObjectGetPropertyDataSize(d, &o, 0, nullptr, &s);
            if (transport == kAudioDeviceTransportTypeVirtual && s > 0) return uidOf(d);
        }
        AudioDeviceID def = 0;
        size = sizeof(def);
        a.mSelector = kAudioHardwarePropertyDefaultOutputDevice;
        AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, nullptr, &size, &def);
        return def != 0 ? uidOf(def) : juce::String();
    }

private:
    static void set(CFMutableDictionaryRef d, const char* key, const juce::String& value)
    {
        auto* k = juce::String(key).toCFString();
        auto* v = value.toCFString();
        CFDictionarySetValue(d, k, v);
        CFRelease(k); CFRelease(v);
    }
    static juce::String uidOf(AudioDeviceID d)
    {
        CFStringRef s = nullptr;
        UInt32 size = sizeof(s);
        AudioObjectPropertyAddress a { kAudioDevicePropertyDeviceUID, kAudioObjectPropertyScopeGlobal, 0 };
        if (AudioObjectGetPropertyData(d, &a, 0, nullptr, &size, &s) != noErr || s == nullptr) return {};
        const auto out = juce::String::fromCFString(s);
        CFRelease(s);
        return out;
    }
    AudioDeviceID id { kAudioObjectUnknown };
    JUCE_DECLARE_NON_COPYABLE(TemporaryDevice)
};

class DeviceChangeTests : public juce::UnitTest
{
public:
    DeviceChangeTests() : juce::UnitTest("Device changes") {}

    static void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }
    template <typename Fn> static bool waitFor(Fn fn, int ms = 6000)
    {
        for (int t = 0; t < ms; t += 20) { if (fn()) return true; pump(20); }
        return fn();
    }

    struct Scene
    {
        juce::AudioFormatManager fmt;
        juce::File               wav { juce::File::createTempFile(".wav") };
        std::unique_ptr<TrackManager> tm { std::make_unique<TrackManager>(fmt) };
        AudioEngine              engine;

        Scene()
        {
            fmt.registerBasicFormats();
            {
                juce::WavAudioFormat f;
                std::unique_ptr<juce::AudioFormatWriter> w(f.createWriterFor(new juce::FileOutputStream(wav), 48000.0, 1, 16, {}, 0));
                juce::AudioBuffer<float> b(1, 48000 * 60);
                b.clear();
                w->writeFromAudioSampleBuffer(b, 0, b.getNumSamples());
            }
            for (int i = 0; i < 6; ++i) tm->addTrack()->addClipToLane0(wav, 0.0, 60.0);
            // 保存済みの機器設定 (~/Library/Utawave) には触れず、出力だけを開く
            engine.getDeviceManager().initialise(0, 2, nullptr, true);
            engine.getDeviceManager().addAudioCallback(&engine);
        }
        ~Scene() { engine.shutdown(); tm.reset(); wav.deleteFile(); }

        juce::String current()
        {
            auto* d = engine.getDeviceManager().getCurrentAudioDevice();
            return d != nullptr ? d->getName() : juce::String();
        }
        bool choose(const juce::String& name, int buffer = 512)
        {
            auto setup = engine.getDeviceManager().getAudioDeviceSetup();
            setup.outputDeviceName = name;
            setup.inputDeviceName  = {};
            setup.bufferSize       = buffer;
            return engine.getDeviceManager().setAudioDeviceSetup(setup, true).isEmpty() && current() == name;
        }
        bool advances()
        {
            const double from = engine.getCurrentPositionSeconds();
            return waitFor([&] { return engine.getCurrentPositionSeconds() > from + 0.02; });
        }
    };

    void runTest() override
    {
        beginTest("Devices come and go while playing (opt-in)");
        if (juce::SystemStats::getEnvironmentVariable("UTAWAVE_DEVICE_TEST", {}).isEmpty())
        {
            logMessage("skipped (set UTAWAVE_DEVICE_TEST=1)");
            return;
        }
        const auto base = TemporaryDevice::findBaseUid();
        expect(base.isNotEmpty(), "an output device exists");
        if (base.isEmpty()) return;
        const juce::String name = "Utawave Test A", other = "Utawave Test B", mirrorName = "Utawave Test M";
        const int rounds = juce::jmax(1, juce::SystemStats::getEnvironmentVariable("UTAWAVE_DEVICE_TEST", "1").getIntValue());

        for (int r = 0; r < rounds; ++r)
        {
            const auto label = "round " + juce::String(r) + ": ";
            auto a = std::make_unique<TemporaryDevice>(name, base);
            expect(a->isValid(), label + "temporary device");
            pump(100);
            Scene s;
            expect(s.choose(name), label + "the temporary device opens");
            s.engine.preparePlayback(*s.tm);
            s.engine.play();
            expect(s.advances(), label + "playback runs");

            // 1) 使っていない機器の抜き差し: 使っている機器はそのまま、再生も続く
            for (int i = 0; i < 6; ++i)
            {
                TemporaryDevice b(other, base);
                pump(i * 13);
            }
            pump(150);
            expectEquals(s.current(), name, label + "an unrelated device does not switch the output");
            expect(s.advances(), label + "playback goes on");

            // 2) 使っている機器のバッファ変更と、別の機器の増減が重なる
            for (int buffer : { 256, 1024, 512 })
            {
                auto b = std::make_unique<TemporaryDevice>(other, base);
                expect(s.choose(name, buffer), label + "buffer change");
                b.reset();
                expect(s.advances(), label + "playback after a buffer change");
            }

            // 3) 配信ミラーの機器が無くなる → つなぎ直すと、選び直さなくても再開する
            {
                auto m = std::make_unique<TemporaryDevice>(mirrorName, base);
                pump(100);
                StreamMirrorOutput mirror;
                expectEquals(mirror.start(mirrorName, s.engine), juce::String(), label + "mirror starts");
                int lost = 0, resumed = 0;
                mirror.onLost = [&] { ++lost; }; mirror.onResumed = [&] { ++resumed; };
                pump(100);
                for (int i = 1; i <= 2; ++i)
                {
                    m.reset();
                    expect(waitFor([&] { return ! mirror.isRunning(); }), label + "the mirror notices the missing device");
                    expect(s.advances(), label + "playback goes on without the mirror device");
                    m = std::make_unique<TemporaryDevice>(mirrorName, base);
                    expect(waitFor([&] { return mirror.isRunning(); }), label + "the mirror comes back by itself");
                    expect(lost == i && resumed == i, label + "told once each: " + juce::String(lost) + " / " + juce::String(resumed));
                    expectEquals(mirror.getActiveDeviceName(), mirrorName);
                    expect(s.advances(), label + "playback goes on with the mirror back");
                }
                mirror.stop(s.engine);
            }

            // 4) 再生中に、使っている機器が無くなる → 別の機器へ移る → 繋ぎ直して選び直せる
            for (int i = 0; i < 3; ++i)
            {
                a.reset();
                expect(waitFor([&] { return s.current() != name; }), label + "the removed device is let go");
                if (s.current().isNotEmpty()) expect(s.advances(), label + "playback continues on another device");
                a = std::make_unique<TemporaryDevice>(name, base);
                expect(waitFor([&] { return s.choose(name); }), label + "the device can be chosen again");
                expect(s.advances(), label + "playback on the reconnected device");
            }

            // 5) 抜いた知らせが届く前に設定変更・終了
            a.reset();
            if (r % 2 == 0) s.choose(name, 256);
            if (r % 3 != 0) pump(r % 3 * 7);
        }
        pump(200);
    }
};

static DeviceChangeTests deviceChangeTests;

} // namespace
#endif
