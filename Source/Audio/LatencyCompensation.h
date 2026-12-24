// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <atomic>

/** 音の遅れと、録音の位置の補正。歌う人は「出力とプラグインの分だけ遅れて聞こえる伴奏」に合わせて歌い、その声は
    「入力の分だけ遅れて」届く。録音したクリップは、合計の分だけ手前へずらして置く。 */
class LatencyCompensation
{
public:
    // 設定 (アプリ全体)。automatic = 下の合計で補正する、manualMs = 手で足す分 (+ で手前へ)
    void setPreference(bool automatic, double manualMs) { useAutomatic.store(automatic); manual.store(manualMs); }
    // 機器の申告値と、いちばん遅いトラック + マスターのプラグインの遅れ (サンプル)
    void setDevice(double sampleRate, int input, int output) { rate.store(sampleRate); in.store(input); out.store(output); }
    void setPlayback(int samples)      { playback.store(samples); }

    double getRoundTripSecs() const    { return secs(in.load() + out.load()); }
    // MIDI 録音の時刻に使う (弾く人は聞こえた音に合わせるので、再生の位置より出力の分だけ過去になる)
    double getOutputSecs() const       { return secs(out.load()); }
    double getPlaybackSecs() const     { return secs(playback.load()); }
    // 録音したクリップを手前へずらす量
    double getRecordingSecs() const    { return (useAutomatic.load() ? getRoundTripSecs() + getPlaybackSecs() : 0.0) + manual.load() * 0.001; }

private:
    double secs(int samples) const     { return samples / rate.load(); }

    std::atomic<double> rate { 48000.0 };
    std::atomic<int>    in { 0 }, out { 0 }, playback { 0 };
    std::atomic<bool>   useAutomatic { true };
    std::atomic<double> manual { 0.0 };
};
