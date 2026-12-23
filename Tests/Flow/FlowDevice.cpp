// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "FlowDevice.h"
#include "../../Source/Audio/AudioDeviceSettings.h"
#include <thread>

FlowDevice& FlowDevice::get()
{
    static FlowDevice d;
    return d;
}

namespace
{

class FakeDevice : public juce::AudioIODevice, private juce::Thread
{
public:
    explicit FakeDevice(const juce::String& name)
        : AudioIODevice(name, "Flow Test"), Thread("flow-device"), inputs(FlowDevice::get().numInputs) {}
    ~FakeDevice() override { close(); }

    juce::StringArray getOutputChannelNames() override { return { "Out 1", "Out 2" }; }
    juce::StringArray getInputChannelNames() override
    {
        juce::StringArray s;
        for (int i = 0; i < inputs; ++i) s.add("In " + juce::String(i + 1));
        return s;
    }
    juce::Array<double> getAvailableSampleRates() override
    {
        if (const int only = FlowDevice::get().onlyRate; only > 0) return { (double) only };
        return { 44100.0, 48000.0 };
    }
    juce::Array<int>    getAvailableBufferSizes() override { return { 512 }; }
    int  getDefaultBufferSize() override { return 512; }

    juce::String open(const juce::BigInteger& in, const juce::BigInteger& out, double sr, int) override
    {
        close();
        activeIn = in;
        activeOut = out;
        activeIn.setRange(inputs, 64, false);
        activeOut.setRange(2, 64, false);
        rate = sr > 0.0 ? sr : 48000.0;
        if (const int only = FlowDevice::get().onlyRate; only > 0) rate = only;
        opened = true;
        return {};
    }
    void close() override { stop(); opened = false; }
    bool isOpen() override { return opened; }

    void start(juce::AudioIODeviceCallback* cb) override
    {
        stop();
        if (! opened || cb == nullptr) return;
        cb->audioDeviceAboutToStart(this);
        callback = cb;
        startThread(juce::Thread::Priority::highest);
    }
    void stop() override
    {
        stopThread(5000);
        if (auto* cb = std::exchange(callback, nullptr)) cb->audioDeviceStopped();
    }
    bool isPlaying() override { return callback != nullptr; }
    juce::String getLastError() override { return {}; }
    int    getCurrentBufferSizeSamples() override { return 512; }
    double getCurrentSampleRate() override { return rate; }
    int    getCurrentBitDepth() override { return 32; }
    juce::BigInteger getActiveOutputChannels() const override { return activeOut; }
    juce::BigInteger getActiveInputChannels()  const override { return activeIn; }
    int getOutputLatencyInSamples() override { return FlowDevice::get().latencyOut; }
    int getInputLatencyInSamples()  override { return FlowDevice::get().latencyIn; }

private:
    void run() override
    {
        using Clock = std::chrono::steady_clock;
        constexpr int num = 512;
        auto& dev = FlowDevice::get();
        const int nIn  = activeIn.countNumberOfSetBits();
        const int nOut = activeOut.countNumberOfSetBits();
        juce::AudioBuffer<float> in(juce::jmax(1, nIn), num), out(juce::jmax(1, nOut), num);
        const auto period = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(num / rate));
        auto next = Clock::now();
        juce::int64 index = 0;

        while (! threadShouldExit())
        {
            if (dev.hang)
            {
                sleep(5);
                next = Clock::now();
                continue;
            }
            const bool silent = dev.silent;
            for (int ch = 0; ch < nIn; ++ch)
                for (int i = 0; i < num; ++i)
                    in.setSample(ch, i, silent ? 0.0f : FlowDevice::inputValue(index + i, ch));
            out.clear();

            auto* engine = dev.engine.load();
            const double before = engine != nullptr ? engine->getCurrentPositionSeconds() : 0.0;
            callback->audioDeviceIOCallbackWithContext(in.getArrayOfReadPointers(), nIn,
                                                       out.getArrayOfWritePointers(), nOut, num, {});
            if (engine != nullptr)
            {
                // 再生位置が 1 ブロック進んだ時だけ控える (停止中・途中で位置が飛んだ時は含めない)
                const double moved = engine->getCurrentPositionSeconds() - before;
                if (std::abs(moved - num / rate) < 1.0e-6)
                    dev.addBlock({ index, before, num, rate });
            }
            for (int ch = 0; ch < nOut; ++ch)
                for (int i = 0; i < num; ++i)
                    if (! std::isfinite(out.getSample(ch, i))) ++dev.brokenOutput;
            dev.addOutputPeak(out.getMagnitude(0, num));

            index += num;
            next += period;
            const auto now = Clock::now();
            if (now > next + std::chrono::milliseconds(200)) next = now;   // 大きく遅れたら追いかけない
            else                                             std::this_thread::sleep_until(next);
        }
    }

    const int inputs;
    juce::BigInteger activeIn, activeOut;
    double rate { 48000.0 };
    bool   opened { false };
    juce::AudioIODeviceCallback* callback { nullptr };
};

class FakeDeviceType : public juce::AudioIODeviceType
{
public:
    FakeDeviceType() : AudioIODeviceType("Flow Test") {}
    void scanForDevices() override {}
    juce::StringArray getDeviceNames(bool) const override { return { "Flow Device A", "Flow Device B" }; }
    int  getDefaultDeviceIndex(bool) const override { return 0; }
    int  getIndexOfDevice(juce::AudioIODevice* d, bool in) const override
    { return d != nullptr ? getDeviceNames(in).indexOf(d->getName()) : -1; }
    bool hasSeparateInputsAndOutputs() const override { return false; }
    juce::AudioIODevice* createDevice(const juce::String& out, const juce::String& in) override
    {
        const auto name = out.isNotEmpty() ? out : in;
        return getDeviceNames(false).contains(name) ? new FakeDevice(name) : nullptr;
    }
};

} // namespace

// Source/Audio/AudioDeviceSettings.cpp の代わり。仮の機器だけを登録してから初期化するので、
// JUCE は本物の機器を調べにいかない (種類が 1 つでも登録済みなら標準の種類を作らない)。
namespace AudioDeviceSettings
{
    juce::File getStateFile() { return {}; }
    std::unique_ptr<juce::XmlElement> loadState() { return nullptr; }
    void saveState(const juce::AudioDeviceManager&) {}

    juce::String initialise(juce::AudioDeviceManager& dm, int numInputs, int numOutputs)
    {
        dm.addAudioDeviceType(std::make_unique<FakeDeviceType>());
        return dm.initialiseWithDefaultDevices(numInputs, numOutputs);
    }

    juce::String getDeviceSummary(const juce::AudioDeviceManager& dm)
    {
        auto* dev = dm.getCurrentAudioDevice();
        return dev != nullptr ? dev->getName() : juce::String();
    }
}
