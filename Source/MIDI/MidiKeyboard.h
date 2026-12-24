// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <atomic>
#include <functional>
#include <vector>

class AudioEngine;

/** つないだ MIDI キーボード 1 台。弾いた音をエンジンへ渡し、録音中はその位置も控える。
    どのトラックで鳴らすか・何を録るかは使う側が決める。弾いた音は MIDI のスレッドで届く。 */
class MidiKeyboard : private juce::MidiInputCallback
{
public:
    explicit MidiKeyboard(AudioEngine& e) : engine(e) {}
    ~MidiKeyboard() override { shutDown(); }

    // ── つなぐ ──
    // 機器は名前で探す (つなぎ直すと識別子が変わることがある)。空なら閉じるだけ。開けたら true
    bool open(const juce::String& deviceName);
    bool isConnected() const { return input != nullptr; }
    bool isStillPluggedIn() const;
    void watchDevices(std::function<void()> onChanged);   // 機器の抜き差しを知らせる
    void shutDown();                                      // 知らせを止めて閉じる

    // ── 弾いた音を録る ──
    void startRecording();
    bool isRecording() const            { return recording.load(); }
    std::vector<juce::MidiMessage> stopRecording();       // 時刻 = 曲の中の位置 (秒)

    // ── ピアノロールのステップ入力 ──
    std::function<void(const juce::MidiMessage&)> onStepInput;   // 画面のスレッドで呼ぶ (音の始まりと終わりだけ)
    void setStepInputWanted(bool on)    { stepInput.store(on); }
    bool isStepInputWanted() const      { return stepInput.load(); }

private:
    void handleIncomingMidiMessage(juce::MidiInput*, const juce::MidiMessage&) override;
    void capture(const juce::MidiMessage&);

    AudioEngine&                     engine;
    std::unique_ptr<juce::MidiInput> input;               // つながっている間だけ
    juce::MidiDeviceListConnection   deviceList;
    std::atomic<bool>                stepInput { false }, recording { false };
    juce::CriticalSection            lock;                // recorded を MIDI のスレッドと画面のスレッドで使う
    std::vector<juce::MidiMessage>   recorded;
    // MIDI のスレッドで写すので、元になるものは画面のスレッドで先に作っておく
    std::shared_ptr<MidiKeyboard*>   self { std::make_shared<MidiKeyboard*>(this) };
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MidiKeyboard)
};
