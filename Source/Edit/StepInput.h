// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "NoteEditor.h"

/** ステップ入力: MIDI キーボードで弾いた音を、入力する位置へ順に置いていく。同時に押した鍵は同じ位置の和音になり、
    全部の鍵を離すと 1 つ進む。 */
class StepInput
{
public:
    explicit StepInput(NoteEditor& e) : edit(e) {}

    bool     isOn() const     { return on; }
    double   position() const { return at; }              // 次に置く位置 (クリップの先頭からの秒)
    SnapMode length() const   { return stepLength; }
    void     setLength(SnapMode m) { stepLength = m; lengthChosen = true; }

    void start(double from);                              // 長さを選んでいなければ、今のグリッドと同じ長さで始める
    void stop();
    void forgetHeldKeys() { heldKeys.clear(); }           // 押している鍵の「離した」が、もう届かない時
    void note(int pitch, float velocity, bool isOn);
    void moveTo(double secs);
    void step(bool forward);                              // 1 つ進む (= 休符) / 戻る

    std::function<void()> onMoved;

private:
    double afterStep(double from) const { return edit.grid.advance(from, edit.grid.beatsOf(stepLength, from)); }

    NoteEditor&   edit;
    bool          on { false }, lengthChosen { false };
    SnapMode      stepLength { SnapMode::Eighth };
    double        at { 0.0 };
    std::set<int> heldKeys;
    double        chordAt { 0.0 };                        // 今置いている和音の位置
};
