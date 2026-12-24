// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <vector>

// ピアノロールの下の欄で編集するもの。番号は、欄を選ぶメニューの並びと同じ
enum class ControlKind { Velocity = 0, PitchBend, Modulation, Expression, Pan, Sustain };

namespace Control
{
    juce::String name(ControlKind);                             // 一覧に出す名前
    juce::String shortName(ControlKind);                        // 欄の左の狭いボタンに出す名前
    int          highest(ControlKind);                          // 値は 0 からここまで
    int          resting(ControlKind);                          // 何も無い時に効いている値
    bool         hasCentre(ControlKind kind);                   // 真ん中が 0 のもの
    juce::String text(ControlKind, int value);                  // 画面に出す値 ("+120" / "L20" / "ON" など)
    bool         matches(const juce::MidiMessage&, ControlKind);
    int          valueOf(const juce::MidiMessage&, ControlKind);
    juce::MidiMessage message(ControlKind, int value, double secs, int channel1);
}

/** ノート以外のイベント (ピッチベンド / コントロールチェンジ) の並び。いつも時刻の順に持つ。 */
class ControlEvents
{
public:
    std::vector<juce::MidiMessage> list;

    int  valueAt(double secs, ControlKind) const;               // その時刻に効いている値
    void remove(double from, double to, ControlKind);           // 両端を含む
    int  insert(const juce::MidiMessage&);                      // 入った場所を返す
    // index の点を、時刻と値を変えて入れ直す。新しい場所を返す
    int  move(int index, const juce::MidiMessage& to);
    void removeOthersAt(int index, ControlKind);                // index と同じ時刻にある、ほかの点を消す
};
