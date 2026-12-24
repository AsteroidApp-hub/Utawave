// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "ClickSynth.h"
#include "DelayLine.h"

class Track;

/** 再生中のメトロノーム。鳴らし方の設定は画面から、音は音のスレッドで作る。
    鳴るのは CLICK トラックがある時だけ (カウントイン中も自動では鳴らさない)。書き出しは blockAt だけを共有し、
    音は自分の ClickSynth で作る。 */
class Metronome
{
public:
    // ── 設定 (画面から) ──
    void  setEnabled(bool b)        { enabled.store(b); }
    void  setBpm(double b)          { bpm.store(b); }
    void  setVolume(float v)        { volume.store(v); }
    void  setPan(float p)           { pan.store(p); }
    void  setSound(int s)           { sound.store(s); }
    void  setBeatsPerBar(int n)     { beatsPerBar.store(n); }
    void  setAccent(bool b)         { accent.store(b); }
    void  setRateMul(float mul)     { rateMul.store(mul); }
    bool  isEnabled() const         { return enabled.load(); }
    float getVolume() const         { return volume.load(); }
    float getPan() const            { return pan.load(); }
    int   getSound() const          { return sound.load(); }
    bool  getAccent() const         { return accent.load(); }
    void  playbackStopped()         { resetPending.store(true, std::memory_order_relaxed); }   // 次は、鳴らす拍を位置から決め直す

    // CLICK トラックのフェーダーとミュート。0.5 = クリックの基本の音量
    void  followFader(float volumeDb, bool muted) { setVolume(juce::Decibels::decibelsToGain(volumeDb) * 0.5f); setEnabled(! muted); }

    // posSecs から始まるブロックで鳴らす条件 (再生と書き出しで共通)
    ClickSynth::Block blockAt(double posSecs, const AppSettings*) const;

    // ── 音のスレッドから ──
    void prepare(int blockSize)     { buf.setSize(2, blockSize, false, true, true); }
    void loopWrapped()              { synth.reset(); }   // 先頭ちょうどの拍も鳴らす
    // out へ足す。click = CLICK トラック (無ければ nullptr)、allowed = 新しい拍を鳴らしてよい (ほかのトラックがソロなら false)
    void mix(float* const* out, int numOut, int numSamples, double sampleRate, double posSecs, const AppSettings*,
             Track* click, bool allowed, DelayLine& delay, juce::AudioPlayHead*);

private:
    std::atomic<bool>   enabled     { false };
    std::atomic<double> bpm         { 120.0 };
    std::atomic<float>  volume      { 0.223342f };   // −7 dB のフェーダー × クリックの基本の音量 0.5
    std::atomic<float>  pan         { 0.0f };
    std::atomic<int>    sound       { 0 };
    std::atomic<int>    beatsPerBar { 4 };
    std::atomic<bool>   accent      { true };
    std::atomic<float>  rateMul     { 1.0f };        // 0.5 = 半分、2 = 倍
    std::atomic<bool>   resetPending { false };

    ClickSynth               synth;                  // ここから下は音のスレッドだけ
    juce::AudioBuffer<float> buf;
    juce::MidiBuffer         noMidi;
    int                      tail { 0 };             // 遅らせている途中の音の残り
};
