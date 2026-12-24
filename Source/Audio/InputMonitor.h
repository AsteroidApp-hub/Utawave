// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "SharedWithAudio.h"

class PluginChain;

/** 入力モニターの「返し」。マイクの音に、トラックの INS・音量・パン・リバーブを掛けて出力へ足す。
    掛けるのは返しにだけで、録音には入らない。停止中も鳴る。 */
class InputMonitor
{
public:
    // 返すトラックの設定。差し替えて渡す (chain はトラックのもの。トラックを消す時は clear を呼ぶ)
    struct Source
    {
        PluginChain* chain   { nullptr };    // 無ければ、そのままの音を返す
        int          inputCh { 0 };          // 録音と同じ入力を聞かせる。モノは中央、ステレオは次の ch を右へ
        bool         stereo  { false };
        float        pan     { 0.0f };
        float        gain    { 1.0f };
    };

    // ── 画面から ──
    void setActive(bool b)          { active.store(b); }
    void setReverbSend(float v)     { reverbSend.store(juce::jlimit(0.0f, 1.0f, v)); }
    void setSource(const Source& s) { source.publish(std::make_shared<const Source>(s)); }   // chain は準備してから渡す
    void clear()                    { source.publishAndWait(std::make_shared<const Source>()); }
    std::shared_ptr<const Source> getSource() const { return source.get(); }
    bool isActive() const           { return active.load(); }

    // ── 音のスレッドから ──
    void prepare(double sampleRate, int blockSize);
    // enabled = 返しを鳴らす (書き出し中は、書き出しのスレッドが同じ INS を使うので休む)
    void mix(const Source&, bool enabled, const float* const* in, int numIn, float* const* out, int numOut, int numSamples);

private:
    static void copyOrClear(juce::AudioBuffer<float>& dest, const float* const (&src)[2], int numSamples, float gain);

    std::atomic<bool>             active     { false };
    std::atomic<float>            reverbSend { 0.0f };
    SharedWithAudio<const Source> source     { std::make_shared<const Source>() };

    juce::Reverb                  reverb;              // ここから下は音のスレッドだけ
    bool                          reverbDirty { false };
    juce::AudioBuffer<float>      reverbBuf, chainBuf;
    int                           preparedSize { 0 };
    juce::MidiBuffer              noMidi;
};
