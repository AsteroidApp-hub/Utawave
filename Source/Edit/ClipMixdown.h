// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave
#pragma once
#include <JuceHeader.h>
#include <vector>
#include "../Audio/ClipCover.h"
#include "../Tracks/AudioClip.h"

// 同じレーンのクリップ群を 1 本の音声へ混ぜる (クリップの結合で使う)。再生と同じ規則で、前面の
// クリップに覆われた部分は混ぜない。clips はレーンの並び順 (後ろが前面)、readers は clips と同じ並び。
namespace ClipMixdown
{
    inline void mix(const std::vector<AudioClip*>& clips,
                    const std::vector<std::unique_ptr<juce::AudioFormatReader>>& readers,
                    double sr, double mixStart, juce::AudioBuffer<float>& mixBuf)
    {
        constexpr int kChunk = 65536;   // 少しずつ読む (長いクリップを丸ごと読むと巨大なバッファが要る)

        std::vector<ClipCover::Clip> bounds;
        for (auto* c : clips)
            bounds.push_back({ c->getStartPosition(), c->getEndPosition(), c->getFadeInSecs(), c->getFadeOutSecs() });

        for (size_t ci = 0; ci < clips.size(); ++ci)
        {
            auto* clip = clips[ci];
            auto* rd   = readers[ci].get();
            for (const auto& seg : ClipCover::visibleSegments(bounds, ci))
            {
                const double skipped = seg.start - clip->getStartPosition();
                const double segDur  = seg.end - seg.start;
                const double fIn  = seg.cutLeft  ? juce::jmin(clip->getFadeInSecs(),  0.010) : clip->getFadeInSecs();
                const double fOut = seg.cutRight ? juce::jmin(clip->getFadeOutSecs(), 0.010) : clip->getFadeOutSecs();

                const int destStart = juce::roundToInt((seg.start - mixStart) * sr);
                const int numSamps  = juce::jmin(juce::roundToInt(segDur * sr), mixBuf.getNumSamples() - destStart);
                if (destStart < 0 || numSamps <= 0) continue;

                juce::AudioBuffer<float> tmp(juce::jmin(2, (int) rd->numChannels), juce::jmin(kChunk, numSamps));
                const auto srcStart = (juce::int64) std::llround((clip->getFileOffset() + skipped) * sr);
                const bool hasEnv = clip->hasGainEnvelope();
                float g0 = clip->getGain();
                for (int base = 0; base < numSamps; base += kChunk)
                {
                    const int len = juce::jmin(kChunk, numSamps - base);
                    rd->read(&tmp, 0, len, srcStart + base, true, true);
                    for (int j = 0; j < len; ++j)
                    {
                        const int i = base + j;
                        const double pos = (double) i / sr;
                        if (hasEnv && (i % 16) == 0)
                            g0 = clip->getGain() * juce::Decibels::decibelsToGain(clip->getEnvelopeDBAt(pos + skipped), -60.0f);
                        float g = g0;
                        if (fIn > 0.0 && pos < fIn)
                            g *= AudioClip::applyFadeCurve((float) (pos / fIn), clip->getFadeInCurve());
                        if (fOut > 0.0 && pos > segDur - fOut)
                            g *= AudioClip::applyFadeCurve((float) ((segDur - pos) / fOut), clip->getFadeOutCurve());
                        for (int ch = 0; ch < mixBuf.getNumChannels(); ++ch)
                            mixBuf.addSample(ch, destStart + i, tmp.getSample(juce::jmin(ch, tmp.getNumChannels() - 1), j) * g);
                    }
                }
            }
        }
    }
}
