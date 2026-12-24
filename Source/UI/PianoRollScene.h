// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "../Edit/StepInput.h"
#include "NotePreview.h"
#include "PianoRollLayout.h"

/** ピアノロールの、操作 (PianoRollGesture) と描画 (PianoRollPainter) が共に見るもの。 */
struct PianoRollScene
{
    PianoRollScene(MidiClip& clip, double bpm) : edit(clip, bpm), step(edit) {}

    NoteEditor      edit;
    StepInput       step;
    PianoRollLayout layout;
    NotePreview     preview;

    static constexpr double kNoPlayhead { -1.0e9 };
    double playhead { kNoPlayhead };                       // クリップの先頭からの秒。負の値は「クリップより前」
    bool   hasPlayhead() const { return playhead > -1.0e6; }

    ControlKind lane { ControlKind::Velocity };            // 下の欄に出しているもの
    struct LaneRange { bool active { false }; double from { 0.0 }, to { 0.0 }; };
    LaneRange laneRange;                                   // 下の欄で選んだ時間の範囲 (Delete でまとめて消す)

    // カーソルの脇に出す今の値
    juce::String     readout;
    juce::Point<int> readoutAt;
    void showReadout(const juce::String&, juce::Point<int>);
    void hideReadout();
    static juce::String velocityText(float velocity) { return juce::String((int) std::lround(velocity * 127.0f)); }

    // 押した所にあるもの。番号は edit.notes / edit.controls.list のもの。無ければ -1
    enum class Part { None, Body, LeftEdge, RightEdge };
    struct NoteHit { int note { -1 }; Part part { Part::None }; explicit operator bool() const { return note >= 0; } };
    NoteHit noteAt(juce::Point<int>) const;
    int     velocityBarAt(juce::Point<int>) const;
    int     controlPointAt(juce::Point<int>) const;

    double contentSecs() const;                            // 横スクロールで動ける長さ
    double clipTimeAt(int x) const { return juce::jlimit(0.0, edit.endSecs(), layout.timeAt(x)); }
    double controlTimeAt(int x, bool onGrid) const;        // 下の欄に点を置く時刻

    std::function<void()>       repaint;
    std::function<void()>       viewChanged;               // 拡大・スクロール・欄の高さを変えた
    std::function<void(double)> seek;
    std::function<void(int)>    laneResized;               // 境目を動かし終えた
};
