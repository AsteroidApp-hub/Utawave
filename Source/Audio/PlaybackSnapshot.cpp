// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "PlaybackSnapshot.h"
#include "ClipFades.h"
#include "FileStreamVoice.h"
#include "../MIDI/InternalSynth.h"
#include "../Tracks/Track.h"
#include "../VST/PluginChain.h"

// ── 番号から引く ─────────────────────────────────────────────────────

Track* PlaybackSnapshot::folderOf(int trackIdx) const noexcept
{
    return trackIdx >= 0 && trackIdx < (int) folderOfTrack.size() ? folderOfTrack[(size_t) trackIdx] : nullptr;
}

ExternalClipRenderer* PlaybackSnapshot::rendererOf(int trackIdx) const noexcept
{
    return trackIdx >= 0 && trackIdx < (int) clipRenderers.size() ? clipRenderers[(size_t) trackIdx].get() : nullptr;
}

PlaybackSnapshot::FolderBus* PlaybackSnapshot::busOf(int trackIdx) noexcept
{
    const int bus = trackIdx >= 0 && trackIdx < (int) folderBusOfTrack.size() ? folderBusOfTrack[(size_t) trackIdx] : -1;
    return bus >= 0 ? &folderBuses[(size_t) bus] : nullptr;
}

InternalSynth* PlaybackSnapshot::synthOf(int trackIdx) const noexcept
{
    return trackIdx >= 0 && trackIdx < (int) synths.size() ? synths[(size_t) trackIdx].get() : nullptr;
}

const PlaybackSnapshot::Midi* PlaybackSnapshot::midiOf(int trackIdx) const noexcept
{
    if (trackIdx >= 0)
        for (const auto& mp : midi)
            if (mp.trackIdx == trackIdx) return &mp;
    return nullptr;
}

bool PlaybackSnapshot::hasBuffer(int trackIdx) const noexcept
{
    return trackIdx >= 0 && trackIdx < (int) trackBuffers.size() && trackIdx < (int) clipScratch.size();
}

juce::AudioBuffer<float>& PlaybackSnapshot::silentBuffer(int trackIdx, int numSamples)
{
    auto& buf = trackBuffers[(size_t) trackIdx];
    buf.setSize(2, numSamples, false, false, true);
    buf.clear();
    return buf;
}

bool PlaybackSnapshot::anySoloed() const noexcept
{
    const auto soloed = [](const Track* t) { return t != nullptr && t->isSoloed(); };
    for (const auto& tp : clipTracks)  if (soloed(tp.second)) return true;
    for (const auto& mp : midi)        if (soloed(mp.track))  return true;
    for (const auto& fb : folderBuses) if (soloed(fb.track))  return true;
    return soloed(clickTrack);
}

void PlaybackSnapshot::delayTrack(int trackIdx, juce::AudioBuffer<float>& audio, int numSamples)
{
    if (trackIdx >= 0 && trackIdx < (int) trackDelays.size()) trackDelays[(size_t) trackIdx].process(audio, numSamples);
}

void PlaybackSnapshot::stopAllNotes()
{
    for (auto& s : synths) if (s) s->allNotesOff();
}

bool PlaybackSnapshot::Midi::isSilent() const
{
    return events.empty() && ! track->isSynthEnabled() && track->getPluginChain().getActivePluginCountAtomic() == 0;
}

void PlaybackSnapshot::GainEnvelope::follow(const Points& now)
{
    const auto& shown = *kept.back();
    const bool same = now.size() == shown.size()
        && std::equal(now.begin(), now.end(), shown.begin(),
                      [](const GainPoint& a, const GainPoint& b) { return a.time == b.time && a.dB == b.dB; });
    if (! same) publish(now);
}

// ── クリップの音 ─────────────────────────────────────────────────────

namespace
{
    // 位置はすべて整数サンプルに直してから計算する。秒のまま掛け戻して端数を切り捨てると、浮動小数の誤差で
    // 境界のたびに 1 サンプルの重複 / 抜けが出る。丸めの境目を 0.5 からわずかにずらし、拍の位置などで端数が
    // ちょうど 0.5 になっても誤差で行き来しないようにする
    juce::int64 toSample(double secs, double sampleRate) { return (juce::int64) std::floor(secs * sampleRate + 0.501); }

    // フェードに掛かっている時だけ、1 サンプルずつ音量を掛ける。録音で途中から消える時は「手前のクリップに
    // 覆われて切られた」のと同じ扱い: フェードは元の端を基準にした形のまま、切れ目に短いフェードだけを足す。
    // 位置は double で計算する (float だと、20 分を超えるクリップの終わりで音量が階段状になりノイズが出る)
    void applyFades(const PlaybackSnapshot::Clip& pc, juce::AudioBuffer<float>& audio, int numSamples,
                    double posInClip, double end, double sampleRate)
    {
        ClipFades fades;
        fades.fadeIn     = (double) pc.fadeInSecs;
        fades.fadeOut    = (double) pc.fadeOutSecs;
        fades.skippedIn  = pc.skippedLeft;
        fades.skippedOut = pc.skippedRight + (pc.clipEnd - end);
        fades.cutLeft    = pc.cutLeft;
        fades.cutRight   = pc.cutRight || end < pc.clipEnd - 1.0e-9;
        if (pc.sourceClip != nullptr)
        {
            fades.inCurve  = pc.sourceClip->getFadeInCurve();
            fades.outCurve = pc.sourceClip->getFadeOutCurve();
        }
        const double duration = end - pc.clipStart, step = 1.0 / sampleRate;
        if (! fades.touches(posInClip, posInClip + (double) numSamples / sampleRate, duration)) return;

        float* const* channels = audio.getArrayOfWritePointers();
        for (int i = 0; i < numSamples; ++i, posInClip += step)
        {
            const float g = fades.gainAt(posInClip, duration);
            for (int ch = 0; ch < audio.getNumChannels(); ++ch) channels[ch][i] *= g;
        }
    }
}

// 1 クリップの、このブロックに掛かる部分を足す
void PlaybackSnapshot::addClip(const Clip& pc, juce::AudioBuffer<float>& output, juce::AudioBuffer<float>& scratch,
                               double posStart, int numSamples, const Reading& how)
{
    if (pc.reader == nullptr) return;
    const double sr  = how.sampleRate;
    const bool recordedOver = pc.sourceTrack != nullptr && pc.sourceTrack->isRecArmed();
    const double end = recordedOver ? juce::jmin(pc.clipEnd, how.muteFrom) : pc.clipEnd;

    const auto blockStart = toSample(posStart, sr);
    const int  offset = (int) juce::jlimit<juce::int64>(0, numSamples, toSample(pc.clipStart, sr) - blockStart);
    const int  length = (int) juce::jmin<juce::int64>(numSamples - offset, toSample(end, sr) - (blockStart + offset));
    if (length <= 0) return;
    const double posInClip = juce::jmax(0.0, posStart - pc.clipStart);

    // ファイルの中の位置は、クリップの始まりではなく「ファイルの先頭が曲のどこに当たるか」から数える。
    // こうすると、分割したクリップ同士も継ぎ目で 1 サンプルもずれない
    const auto fileSample = std::abs(pc.fileSampleRate - sr) < 0.5
        ? juce::jmax<juce::int64>(0, blockStart + offset + toSample(pc.fileOffset - pc.clipStart, sr))
        : toSample(pc.fileOffset + posInClip, pc.fileSampleRate);

    // 2 チャンネルまでしか使わない。前もって確保した大きさに収まるので、ここでは確保が起きない
    scratch.setSize(juce::jmin(2, (int) pc.reader->numChannels), length, false, false, true);
    scratch.clear();
    if (how.ahead && pc.voice != nullptr)
        pc.voice->read(scratch, 0, length, fileSample);
    else
        pc.reader->read(&scratch, 0, length, fileSample, true, true);

    applyFades(pc, scratch, length, posInClip, end, sr);

    float gain = pc.sourceClip != nullptr ? pc.sourceClip->getGain() : 1.0f;   // 再生中に動かしても、すぐ効く
    const auto* env = pc.envelope != nullptr ? pc.envelope->current.load(std::memory_order_acquire) : nullptr;
    if (env != nullptr && ! env->empty())
    {
        const double from = posInClip + pc.skippedLeft;
        const auto gainAt = [&](double t) { return gain * juce::Decibels::decibelsToGain(AudioClip::envelopeDBAt(*env, t), -60.0f); };
        scratch.applyGainRamp(0, length, gainAt(from), gainAt(from + (double) length / sr));
        gain = 1.0f;
    }
    for (int ch = 0; ch < output.getNumChannels(); ++ch)
        output.addFrom(ch, offset, scratch, juce::jmin(ch, scratch.getNumChannels() - 1), 0, length, gain);
}

void PlaybackSnapshot::addClips(int trackIdx, juce::AudioBuffer<float>& dest, juce::AudioBuffer<float>& scratch,
                                double posStart, int numSamples, const Reading& how) const
{
    if (trackIdx < 0 || trackIdx >= (int) clipsByTrack.size()) return;
    for (const int i : clipsByTrack[(size_t) trackIdx])
        if (const auto& clip = clips[(size_t) i]; ! clip.externallyRendered)
            addClip(clip, dest, scratch, posStart, numSamples, how);
}
