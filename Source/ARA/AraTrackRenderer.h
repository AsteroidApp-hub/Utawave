// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <utility>
#include "../Audio/ExternalClipRenderer.h"
#include "../VST/PluginGuard.h"

// ARA プラグインインスタンスを再生役として包む。audio thread は renderBlock だけを TryLock で
// 呼び、message thread の準備/停止/破棄とは lock で排他する (止めている間は無音で返る)。
class AraTrackRenderer final : public ExternalClipRenderer
{
public:
    explicit AraTrackRenderer(std::unique_ptr<juce::AudioPluginInstance> inst) : instance(std::move(inst)) {}
    ~AraTrackRenderer() override { releaseInstance(); }

    juce::AudioPluginInstance* getInstance() const { return instance.get(); }

    void prepareIfNeeded(double sampleRate, int maxBlockSize) override
    {
        const juce::SpinLock::ScopedLockType l(lock);
        if (instance == nullptr || sampleRate <= 0.0 || maxBlockSize <= 0) return;
        if (prepared && juce::exactlyEqual(sampleRate, preparedSr) && maxBlockSize == preparedBs) return;
        preparedSr = sampleRate;
        preparedBs = maxBlockSize;
        if (! deactivated)
            prepareLocked();
    }

    bool renderBlock(juce::AudioBuffer<float>& out, int numSamples, juce::AudioPlayHead* playHead) noexcept override
    {
        const juce::SpinLock::ScopedTryLockType l(lock);
        if (! l.isLocked()) return false;
        return renderLocked(out, numSamples, playHead);
    }

    bool renderBlockOffline(juce::AudioBuffer<float>& out, int numSamples, juce::AudioPlayHead* playHead) override
    {
        // 鳴らすクリップが 1 つも無い (全部バイパス中 / 音声が見つからない) 時は呼ばない。
        // Melodyne はこの状態で書き出しの処理を頼まれると、戻ってこなくなる
        if (clipsToPlay.load() == 0) return true;
        const juce::SpinLock::ScopedLockType l(lock);
        return renderLocked(out, numSamples, playHead);
    }
    void setClipsToPlay(int n) noexcept { clipsToPlay.store(n); }

    void setOfflineRenderMode(bool offline, double sampleRate, int maxBlockSize) override
    {
        const juce::SpinLock::ScopedLockType l(lock);
        if (instance == nullptr || sampleRate <= 0.0 || maxBlockSize <= 0) return;
        releaseLocked();
        PluginGuard::call([&] { instance->setNonRealtime(offline); });
        preparedSr = sampleRate;
        preparedBs = maxBlockSize;
        if (! deactivated)
            prepareLocked();
    }

    int getLatencySamples() const noexcept override { return latency.load(); }

    // 受け持つクリップを足したり外したりする前後に呼ぶ (ARA は、プラグインが止まっている間しか許さない)。
    // 止まっている時の deactivate と、動いている時の reactivate は何もしない
    void deactivate()
    {
        const juce::SpinLock::ScopedLockType l(lock);
        if (deactivated) return;
        deactivated = true;
        releaseLocked();
    }
    void reactivate()
    {
        const juce::SpinLock::ScopedLockType l(lock);
        if (! deactivated) return;
        deactivated = false;
        if (preparedSr > 0.0 && preparedBs > 0) prepareLocked();
    }

    void releaseInstance()
    {
        const juce::SpinLock::ScopedLockType l(lock);
        if (instance == nullptr) return;
        releaseLocked();
        instance.reset();
    }

    // エラーで止まったことを、最初の 1 回だけ true で知らせる (message thread)
    bool takeFailure() noexcept { return failed.load() && ! std::exchange(told, true); }

private:
    bool renderLocked(juce::AudioBuffer<float>& out, int numSamples, juce::AudioPlayHead* playHead) noexcept
    {
        if (! prepared || instance == nullptr
            || numSamples <= 0 || numSamples > work.getNumSamples())
            return false;

        juce::AudioBuffer<float> view(work.getArrayOfWritePointers(), work.getNumChannels(), numSamples);
        view.clear();
        instance->setPlayHead(playHead);
        juce::MidiBuffer mb;
        if (! PluginGuard::call([&] { instance->processBlock(view, mb); }))
        {
            fail();
            return false;
        }

        for (int c = 0; c < view.getNumChannels(); ++c)
            PluginGuard::repair(view.getWritePointer(c), numSamples);
        for (int c = 0; c < out.getNumChannels(); ++c)
            out.addFrom(c, 0, view, juce::jmin(c, view.getNumChannels() - 1), 0, numSamples);
        return true;
    }

    void releaseLocked()
    {
        if (prepared && instance != nullptr) PluginGuard::call([&] { instance->releaseResources(); });
        prepared = false;
    }
    void fail() noexcept
    {
        prepared = false;
        latency.store(0);
        failed.store(true);
        PluginGuard::changes.fetch_add(1, std::memory_order_release);
    }

    void prepareLocked()
    {
        releaseLocked();
        if (failed.load()) return;   // エラーを起こしたものは二度と使わない (曲を開き直すと作り直す)
        if (! PluginGuard::call([&]
            {
                instance->setRateAndBufferSizeDetails(preparedSr, preparedBs);
                instance->prepareToPlay(preparedSr, preparedBs);
            }))
        {
            fail();
            return;
        }
        const int ch = juce::jmax(2, instance->getTotalNumInputChannels(),
                                     instance->getTotalNumOutputChannels());
        work.setSize(ch, preparedBs, false, true, false);
        latency.store(instance->getLatencySamples());
        prepared = true;
    }

    std::unique_ptr<juce::AudioPluginInstance> instance;
    juce::SpinLock lock;
    juce::AudioBuffer<float> work;
    double preparedSr { 0.0 };
    int    preparedBs { 0 };
    bool   prepared    { false };
    bool   deactivated { false };
    std::atomic<bool> failed { false };
    bool   told        { false };
    std::atomic<int> latency { 0 };
    std::atomic<int> clipsToPlay { 0 };
};
