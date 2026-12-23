// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "LufsMeter.h"
#include "../Tracks/Track.h"

// 1 つのレーンに並ぶクリップをつなげて測ったラウドネス
namespace LaneLoudness
{
    enum class Status { measured, noClips, unreadable, tooQuiet };
    struct Result { Status status { Status::noClips }; double lufs { 0.0 }; };

    inline Result measure(const Lane* lane, juce::AudioFormatManager& formats)
    {
        if (lane == nullptr || lane->clips.empty()) return {};

        std::vector<const AudioClip*> clips;
        for (auto& c : lane->clips) clips.push_back(c.get());
        std::stable_sort(clips.begin(), clips.end(),
                         [](auto* a, auto* b) { return a->getStartPosition() < b->getStartPosition(); });

        // 形式は、最初に置いたクリップではなく「最初に読めたもの」に合わせる。違う形式のクリップは数えない
        std::unique_ptr<LufsMeter::Measurer> meter;
        double rate = 0.0;
        int channels = 0;
        const auto open = [&formats](const AudioClip& c)
        {
            std::unique_ptr<juce::AudioFormatReader> r(formats.createReaderFor(c.getFile()));
            if (r != nullptr && (r->sampleRate <= 0.0 || r->numChannels == 0)) r.reset();
            return r;
        };
        for (auto& c : lane->clips)
            if (auto r = open(*c))
            {
                rate = r->sampleRate; channels = (int) r->numChannels;
                meter = std::make_unique<LufsMeter::Measurer>(rate, channels);
                break;
            }
        if (meter == nullptr) return { Status::unreadable };

        const int block = juce::jmax(1024, (int) (rate * 0.05));
        juce::AudioBuffer<float> buffer(channels, block);
        for (auto* c : clips)
        {
            auto r = open(*c);
            if (r == nullptr || std::abs(r->sampleRate - rate) > 1.0 || (int) r->numChannels != channels) continue;
            const auto from = (juce::int64) juce::jmax(0.0, c->getFileOffset() * rate);
            const auto to   = juce::jmin(r->lengthInSamples, (juce::int64) ((c->getFileOffset() + c->getDuration()) * rate));
            if (to <= from) continue;

            meter->resetFilters();
            for (auto pos = from; pos < to; pos += block)
            {
                const int n = (int) juce::jmin((juce::int64) block, to - pos);
                buffer.clear();
                r->read(&buffer, 0, n, pos, true, true);
                juce::AudioBuffer<float> part(buffer.getArrayOfWritePointers(), channels, 0, n);
                meter->processBuffer(part, c->getGain());
            }
        }
        const double lufs = meter->getIntegratedLufs();
        if (!std::isfinite(lufs)) return { Status::tooQuiet };
        return { Status::measured, lufs };
    }
}
