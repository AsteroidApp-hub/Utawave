// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "AppAudioCapture.h"
#include "AudioEngine.h"

// アプリケーショントラック (ブラウザなどの音を取り込むトラック) と、実際の取り込みを合わせる。
// トラックの追加・削除・アプリの選び直し・Undo・曲の切り替えを 1 つずつ拾わず、20Hz の定期処理で
// 今のトラックと見比べる。音の処理 (audio thread) へ渡すものはトラックを指さないので、トラックを消しても安全。
class AppTrackCaptures
{
public:
    void sync(TrackManager&, AudioEngine&);
    void stop(AudioEngine&);

private:
    struct Capture
    {
        const Track* track { nullptr };   // 比べるためだけに使う (消えていることがある)
        juce::String exe;
        std::unique_ptr<AppAudioCapture> device;                 // アプリ未選択や、始められなかった時は無し
        std::shared_ptr<AudioEngine::AppCaptureVoice> voice;
    };
    static Capture start(Track&, double sampleRate);
    static bool matches(const std::vector<Capture>&, const std::vector<Track*>&);

    std::vector<Capture> captures;   // アプリケーショントラックの並び順
};
