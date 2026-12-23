// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "AppTrackCaptures.h"
#include "PanLaw.h"
#include "../Tracks/TrackManager.h"
#include <algorithm>

void AppTrackCaptures::stop(AudioEngine& engine)
{
    engine.setAppCaptureVoices(nullptr);   // 先に音の処理から外す
    captures.clear();                      // 取り込みのスレッドはここで終わる
}

AppTrackCaptures::Capture AppTrackCaptures::start(Track& track, double sampleRate)
{
    Capture c { &track, track.getAppCaptureExe(), nullptr, nullptr };
    if (c.exe.isEmpty()) return c;
    auto device = std::make_unique<AppAudioCapture>();
    if (device->start(c.exe, sampleRate).isNotEmpty()) return c;   // 対応していない環境など
    c.voice        = std::make_shared<AudioEngine::AppCaptureVoice>();
    c.voice->ring  = device->getRing();
    c.voice->chain = &track.getPluginChain();   // トラックを消す時は clearPlayback が、音の処理が手放すまで待つ
    c.device       = std::move(device);
    return c;
}

// 並びも含めて同じか。並べ替えだけなら、下の作り直しで同じ取り込みがそのまま使われる
bool AppTrackCaptures::matches(const std::vector<Capture>& captures, const std::vector<Track*>& tracks)
{
    return std::equal(captures.begin(), captures.end(), tracks.begin(), tracks.end(),
                      [](const Capture& c, const Track* t) { return c.track == t && c.exe == t->getAppCaptureExe(); });
}

void AppTrackCaptures::sync(TrackManager& trackManager, AudioEngine& engine)
{
    auto tracks = trackManager.getTracks();
    tracks.erase(std::remove_if(tracks.begin(), tracks.end(), [](const Track* t) { return !t->isAppCaptureTrack(); }), tracks.end());

    if (!matches(captures, tracks))
    {
        std::vector<Capture> next;
        for (auto* t : tracks)
        {
            // 変わっていないものは続けて使う (音を途切れさせない)
            const auto same = std::find_if(captures.begin(), captures.end(), [t](const Capture& c)
                                           { return c.track == t && c.exe == t->getAppCaptureExe() && c.device != nullptr; });
            next.push_back(same != captures.end() ? std::move(*same) : start(*t, engine.getSampleRate()));
        }
        auto voices = std::make_shared<AudioEngine::AppCaptureVoices>();
        for (auto& c : next)
            if (c.voice != nullptr && c.voice->ring != nullptr) voices->push_back(c.voice);
        engine.setAppCaptureVoices(voices->empty() ? nullptr : voices);
        captures = std::move(next);   // 使わなくなった取り込みはここで止まる
    }

    for (size_t i = 0; i < tracks.size(); ++i)
    {
        auto* voice = captures[i].voice.get();
        if (voice == nullptr) continue;
        auto& track = *tracks[i];
        engine.ensureLiveChainPrepared(track.getPluginChain());   // プラグインを挿した後や、機器を替えた後のため
        const auto [left, right] = balancePan(track.getPan(), juce::Decibels::decibelsToGain(track.getVolume(), -60.0f));
        voice->gainL   .store(left,             std::memory_order_relaxed);
        voice->gainR   .store(right,            std::memory_order_relaxed);
        voice->mute    .store(track.isMuted(),  std::memory_order_relaxed);
        voice->solo    .store(track.isSoloed(), std::memory_order_relaxed);
        voice->trackIdx.store(trackManager.indexOf(&track), std::memory_order_relaxed);
    }
}
