// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <algorithm>
#include <array>
#include <cmath>
#include "DelayLine.h"
#include "MixBus.h"
#include "PanLaw.h"
#include "../Tracks/Track.h"
#include "../VST/PluginChain.h"

// 再生 (AudioEngine_Playback.cpp) と書き出し (AudioEngine_Export.cpp) が同じ音になるように、
// 両方が使う計算をここに 1 つだけ置く。audio thread から呼ぶので確保・ロックはしない。
namespace EngineParts
{
    // ── 簡易リバーブ ──

    // プレート風のキャラクタ。再生 / モニターの返し / 書き出しで同じ設定にして、同じ残響にする
    inline juce::Reverb::Parameters plateReverb()
    {
        juce::Reverb::Parameters p;
        p.roomSize   = 0.82f;   // 長めの残響
        p.damping    = 0.22f;   // 高域を残す
        p.wetLevel   = 1.0f;    // ウェットだけ返す (ドライは送り元で確保済み)
        p.dryLevel   = 0.0f;
        p.width      = 1.0f;
        p.freezeMode = 0.0f;
        return p;
    }

    // 設定を先に渡す (setSampleRate が今の設定値で始める)。逆の順だと鳴り始めの 10ms だけ
    // 初期値から移っていき、原音が余計に混ざる
    inline void prepareReverb(juce::Reverb& r, double sampleRate)
    {
        r.setParameters(plateReverb());
        r.setSampleRate(sampleRate);
    }

    // ── 足し合わせ ──

    // トラックのフェーダーとパンを合わせた左右のゲイン
    inline PanGains trackGains(const Track* track)
    {
        return track != nullptr ? balancePan(track->getPan(), juce::Decibels::decibelsToGain(track->getVolume()))
                                : PanGains{};
    }

    // このトラックの音が聞こえるか。フォルダのミュート / ソロは中のトラックに引き継ぐ
    inline bool isAudible(const Track& t, const Track* folder, bool anySolo)
    {
        if (t.isMuted() || (folder != nullptr && folder->isMuted())) return false;
        return ! anySolo || t.isSoloed() || (folder != nullptr && folder->isSoloed());
    }

    inline void addStereo(juce::AudioBuffer<float>& dest, const juce::AudioBuffer<float>& src, int n, PanGains g)
    {
        dest.addFrom(0, 0, src, 0, 0, n, g.l);
        dest.addFrom(1, 0, src, 1, 0, n, g.r);
    }

    // フェーダーとパンを掛けた音を dest へ、リバーブに送る分を send へ足す
    inline void mixPostFader(const Track* track, const juce::AudioBuffer<float>& src, int n, PanGains g,
                             juce::AudioBuffer<float>& dest, MixBus& send)
    {
        addStereo(dest, src, n, g);
        const float rs = track != nullptr ? Track::reverbSendGain(track->getReverbSend()) : 0.0f;
        if (rs > 0.0001f) addStereo(send.begin(n), src, n, { g.l * rs, g.r * rs });
    }

    // INS を通す。何も挿していなければロックも取らない
    inline void runInserts(PluginChain& chain, juce::AudioBuffer<float>& buf, juce::MidiBuffer& midi,
                           juce::AudioPlayHead* head)
    {
        if (chain.getActivePluginCountAtomic() > 0) chain.processBlock(buf, midi, head);
    }

    // 合成したクリック (左だけに入っている) を両 ch に広げ、CLICK トラックの INS と遅延補正を通す
    inline void finishClick(Track* click, juce::AudioBuffer<float>& buf, juce::MidiBuffer& midi,
                            juce::AudioPlayHead* head, DelayLine& delay, int numSamples)
    {
        buf.copyFrom(1, 0, buf, 0, 0, numSamples);
        if (click != nullptr) runInserts(click->getPluginChain(), buf, midi, head);
        delay.process(buf, numSamples);
    }

    // ── MIDI ──

    inline void addAllNotesOff(juce::MidiBuffer& mb)
    {
        for (int ch = 1; ch <= 16; ++ch) mb.addEvent(juce::MidiMessage::allNotesOff(ch), 0);
    }

    // 鳴っているかもしれない音を全て止める (停止/シーク/ループの折り返し用)。all-notes-off に
    // 反応しない音源もあるので、クリップに出てくるノートの note-off も個別に送る。
    // キーボードの演奏先 (all=false) では、押さえている鍵の音まで切らないようクリップのノートだけ止める
    inline void addClipNotesOff(juce::MidiBuffer& mb, const std::vector<juce::MidiMessage>& events, int transpose, bool all)
    {
        std::array<bool, 16 * 128> seen {};
        for (const auto& m : events)
            if (m.isNoteOn() && m.getChannel() >= 1)
                seen[(size_t) ((m.getChannel() - 1) * 128 + juce::jlimit(0, 127, m.getNoteNumber() + transpose))] = true;
        for (int ch = 0; ch < 16; ++ch)
        {
            for (int note = 0; note < 128; ++note)
                if (seen[(size_t) (ch * 128 + note)])
                    mb.addEvent(juce::MidiMessage::noteOff(ch + 1, note), 0);
            if (! all) continue;
            mb.addEvent(juce::MidiMessage::controllerEvent(ch + 1, 64, 0), 0);   // サスティーンを離す
            mb.addEvent(juce::MidiMessage::allNotesOff(ch + 1), 0);
        }
    }

    // posStart より前にあった Program Change / Control Change / Pitch Bend / Channel Pressure の
    // 「最後の値」をブロック先頭へ送り直す (途中からの再生・書き出しでも音色やベンドを合わせる)。
    // CC 全部 → PC → PB → CP の順 (PC で音色が変わってから CC が効く事故を避ける)。
    // events は時刻の昇順
    inline void addStateBefore(juce::MidiBuffer& mb, const std::vector<juce::MidiMessage>& events, double posStart)
    {
        std::array<int, 16> lastPC;           lastPC.fill(-1);
        std::array<int, 16> lastPitchBend;    lastPitchBend.fill(-1);
        std::array<int, 16> lastChanPressure; lastChanPressure.fill(-1);
        std::array<int, 16 * 128> lastCC;     lastCC.fill(-1);   // channel * 128 + CC 番号

        // 位置より前に指定が無い分は初期値に戻す。これが無いと、曲の途中で上げたベンドやペダルが
        // 頭から再生し直しても (書き出しでも) 音源に残ったまま鳴る。戻すのはこのトラックが使っている
        // チャンネルのベンドと、トラックのどこかで使っている操作だけ (音源側の設定を勝手に変えない)
        for (const auto& m : events)
        {
            const int ch = m.getChannel() - 1;
            if (ch < 0 || ch >= 16) continue;
            lastPitchBend[(size_t) ch] = 8192;
            if (m.isChannelPressure()) lastChanPressure[(size_t) ch] = 0;
            if (! m.isController()) continue;
            const int cc = m.getControllerNumber();
            const int def = (cc == 1 || (cc >= 64 && cc <= 69)) ? 0     // モジュレーション / ペダル類
                          : cc == 11 ? 127                               // エクスプレッション
                          : cc == 10 ? 64 : -1;                          // パン
            if (def >= 0) lastCC[(size_t) (ch * 128 + cc)] = def;
        }

        for (const auto& m : events)
        {
            if (m.getTimeStamp() >= posStart) break;
            const int ch = m.getChannel() - 1;
            if (ch < 0 || ch >= 16) continue;
            if (m.isProgramChange())        lastPC[(size_t) ch] = m.getProgramChangeNumber();
            else if (m.isController())      lastCC[(size_t) (ch * 128 + m.getControllerNumber())] = m.getControllerValue();
            else if (m.isPitchWheel())      lastPitchBend[(size_t) ch] = m.getPitchWheelValue();
            else if (m.isChannelPressure()) lastChanPressure[(size_t) ch] = m.getChannelPressureValue();
        }

        for (int i = 0; i < 16 * 128; ++i)
            if (lastCC[(size_t) i] >= 0)
                mb.addEvent(juce::MidiMessage::controllerEvent(i / 128 + 1, i % 128, lastCC[(size_t) i]), 0);
        for (int ch = 0; ch < 16; ++ch)
            if (lastPC[(size_t) ch] >= 0)
                mb.addEvent(juce::MidiMessage::programChange(ch + 1, lastPC[(size_t) ch]), 0);
        for (int ch = 0; ch < 16; ++ch)
            if (lastPitchBend[(size_t) ch] >= 0)
                mb.addEvent(juce::MidiMessage::pitchWheel(ch + 1, lastPitchBend[(size_t) ch]), 0);
        for (int ch = 0; ch < 16; ++ch)
            if (lastChanPressure[(size_t) ch] >= 0)
                mb.addEvent(juce::MidiMessage::channelPressureChange(ch + 1, lastChanPressure[(size_t) ch]), 0);
    }

    // posStart で鳴っている途中のノートを、今の移調で鳴らし直す (再生中に移調を変えた時)
    inline void addHeldNotes(juce::MidiBuffer& mb, const std::vector<juce::MidiMessage>& events, double posStart, int transpose)
    {
        std::array<juce::uint8, 16 * 128> heldVel {};   // channel * 128 + note → 強さ (0 = 鳴っていない)
        for (const auto& m : events)
        {
            if (m.getTimeStamp() >= posStart) break;
            if (! m.isNoteOnOrOff()) continue;
            const int ch = m.getChannel() - 1, note = m.getNoteNumber();
            if (ch < 0 || ch >= 16 || note < 0 || note > 127) continue;
            heldVel[(size_t) (ch * 128 + note)] = m.isNoteOn() ? (juce::uint8) m.getVelocity() : (juce::uint8) 0;
        }
        for (int i = 0; i < 16 * 128; ++i)
            if (const auto vel = heldVel[(size_t) i]; vel != 0)
                mb.addEvent(juce::MidiMessage::noteOn(i / 128 + 1, juce::jlimit(0, 127, i % 128 + transpose), vel), 0);
    }

    // このブロック [posStart, posEnd) に入るイベントを、移調して足す。posEnd には次のブロックの posStart と
    // 同じ値を渡す。計算の仕方が違うと最後の桁がずれて、境目ちょうどの音が 2 回鳴ったり抜けたりする
    inline void addBlockEvents(juce::MidiBuffer& mb, const std::vector<juce::MidiMessage>& events,
                               double posStart, double posEnd, int n, double sampleRate, int transpose)
    {
        auto it = std::lower_bound(events.begin(), events.end(), posStart,
                                   [](const juce::MidiMessage& m, double v) { return m.getTimeStamp() < v; });
        for (; it != events.end() && it->getTimeStamp() < posEnd; ++it)
        {
            juce::MidiMessage out = *it;
            if (transpose != 0 && out.isNoteOnOrOff())
                out.setNoteNumber(juce::jlimit(0, 127, out.getNoteNumber() + transpose));
            mb.addEvent(out, juce::jlimit(0, n - 1, (int) ((it->getTimeStamp() - posStart) * sampleRate)));
        }
    }
}
