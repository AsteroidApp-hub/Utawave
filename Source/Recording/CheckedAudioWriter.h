// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <atomic>
#include <memory>

/**
    書き込みの失敗を記録する AudioFormatWriter。

    juce の ThreadedWriter は中の writer が失敗しても (ディスクの空き不足 / 外付けディスクが
    外れた等) 戻り値を捨てるため、録音が書けていないことに誰も気づけない。実際の writer を包み、
    失敗したら failed を立てる。
*/
class CheckedAudioWriter final : public juce::AudioFormatWriter
{
public:
    CheckedAudioWriter(std::unique_ptr<juce::AudioFormatWriter> w,
                       std::shared_ptr<std::atomic<bool>> failedFlag)
        : juce::AudioFormatWriter(nullptr, w->getFormatName(), w->getSampleRate(),
                                  (unsigned int) w->getNumChannels(),
                                  (unsigned int) w->getBitsPerSample()),
          inner(std::move(w)), failed(std::move(failedFlag))
    {
        usesFloatingPointData = inner->isFloatingPoint();
    }

    bool write(const int** samples, int numSamples) override
    {
        const bool ok = inner->write(samples, numSamples);
        if (! ok) failed->store(true);
        return ok;
    }

    bool flush() override { return inner->flush(); }

private:
    std::unique_ptr<juce::AudioFormatWriter> inner;
    std::shared_ptr<std::atomic<bool>> failed;
};
