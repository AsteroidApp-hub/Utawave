// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "LevelMeter.h"

/** 入力・トラック・マスターのメーター。音のスレッドが測り、画面が読む (どちらも待たない) */
class EngineMeters
{
public:
    static constexpr int kMaxInputs = 32;
    static constexpr int kMaxTracks = 1024;   // 固定なので、トラックを足しても音のスレッドとぶつからない

    // ── 画面から (dB。範囲外の番号は無音) ──
    float getPeakL() const                { return master.l.peakDb.load(); }
    float getPeakR() const                { return master.r.peakDb.load(); }
    float getVUL() const                  { return master.l.vuDb.load(); }
    float getVUR() const                  { return master.r.vuDb.load(); }
    float getPeakHoldL() const            { return holdL.load(); }
    float getPeakHoldR() const            { return holdR.load(); }
    void  resetPeakHold()                 { holdL.store(LevelMeter::kFloorDb); holdR.store(LevelMeter::kFloorDb); }
    float getInputPeak(int ch) const      { return isInput(ch) ? inputs[ch].peakDb.load() : LevelMeter::kFloorDb; }
    float getInputVU(int ch) const        { return isInput(ch) ? inputs[ch].vuDb.load()   : LevelMeter::kFloorDb; }
    float getTrackPeakL(int track) const  { return isTrack(track) ? tracks[track].l.peakDb.load() : LevelMeter::kFloorDb; }
    float getTrackPeakR(int track) const  { return isTrack(track) ? tracks[track].r.peakDb.load() : LevelMeter::kFloorDb; }
    float getTrackVUL(int track) const    { return isTrack(track) ? tracks[track].l.vuDb.load()   : LevelMeter::kFloorDb; }
    float getTrackVUR(int track) const    { return isTrack(track) ? tracks[track].r.vuDb.load()   : LevelMeter::kFloorDb; }
    void  setTrackCount(int n)            { trackCount.store(juce::jmin(n, kMaxTracks)); }   // 下げる計算を、ある分だけにする

    // ── 音のスレッドから ──
    void deviceChanged()                  { coefFor = -1; }
    void beginBlock(double sampleRate, int numSamples);
    // listening = 測る (そうでなければ静かに下げる)
    void measureInputs(const float* const* in, int numIn, int numSamples, bool listening);
    void measureTrack(int track, const juce::AudioBuffer<float>&, int numSamples, PanGains);
    void decayUnfedTracks();              // このブロックで鳴らなかったトラックを下げる (下げないと最後の値で止まる)
    void measureMaster(const juce::AudioBuffer<float>&, int numSamples);
    void measureStopped(const float* const* out, int numOut, int numSamples);   // 停止中。試聴やキーボードの音

private:
    static bool isInput(int ch)           { return ch >= 0 && ch < kMaxInputs; }
    static bool isTrack(int track)        { return track >= 0 && track < kMaxTracks; }

    StereoMeter        master;
    std::atomic<float> holdL { LevelMeter::kFloorDb }, holdR { LevelMeter::kFloorDb };
    LevelMeter         inputs[kMaxInputs];
    StereoMeter        tracks[kMaxTracks];         // 音量とパンの後
    std::atomic<int>   trackCount { 0 };
    bool               fed[kMaxTracks] {};         // このブロックで測ったか (ここから下は音のスレッドだけ)
    float              coef    { 0.0f };           // ブロックの長さが変わった時だけ計算し直す
    int                coefFor { -1 };
};
