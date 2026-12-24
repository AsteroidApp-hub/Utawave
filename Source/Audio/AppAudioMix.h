// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "SharedWithAudio.h"
#include "StreamMirrorRing.h"

class EngineMeters;
class PluginChain;

/** アプリケーショントラックの音 (ブラウザなどの音) を出力へ混ぜる。ヘッドホンと配信ミラーには乗り、
    録音と書き出しには入らない。取り込みは AppTrackCaptures。 */
class AppAudioMix
{
public:
    // アプリケーショントラック 1 本分。トラックは指さず、値を画面のスレッドが書き写す
    struct Voice
    {
        std::shared_ptr<StreamMirrorRing> ring;       // 書くのは取り込みのスレッド
        StreamMirrorReader reader;                    // 音のスレッドだけ
        std::atomic<float> gainL { 1.0f }, gainR { 1.0f };   // 音量 × パン
        std::atomic<bool>  mute  { false }, solo { false };
        std::atomic<int>   trackIdx { -1 };           // メーターの出し先
        PluginChain*       chain { nullptr };         // トラックの INS。トラックを消す時は clearPlayback が待つ
    };
    using Voices = std::vector<std::shared_ptr<Voice>>;

    // ── 画面から ──
    void setVoices(std::shared_ptr<const Voices> v) { voices.publish(std::move(v)); }   // 空 / nullptr = 無し
    void clear()                                    { voices.publishAndWait(nullptr); }
    bool isEmpty() const                            { const auto v = voices.get(); return v == nullptr || v->empty(); }

    // ── 音のスレッドから ──
    std::shared_ptr<const Voices> getVoices() const { return voices.get(); }
    static bool anySoloed(const Voices*);
    void prepare(int blockSize);
    void mix(const Voices*, bool anySolo, float* const* out, int numOut, int numSamples, double sampleRate,
             juce::AudioPlayHead*, EngineMeters&);

private:
    SharedWithAudio<const Voices> voices;
    std::vector<float>            left, right;        // ここから下は音のスレッドだけ
    juce::MidiBuffer              noMidi;
};
