// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "FloatingWindows.h"

/** 開いているピアノロール。MIDI クリップ 1 つにつき 1 枚。 */
class PianoRollWindows
{
public:
    explicit PianoRollWindows(juce::Component& main) : mainScreen(main) {}

    // すでに開いていれば手前に出して nullptr。新しく開いたら、つなぐために中身を返す。
    // playhead = 曲の中の再生位置 (クリップの中にあれば、そこを見せる)
    PianoRollEditor* open(MidiClip&, const juce::String& name, double bpm, double playhead);
    void closeFor(const MidiClip*);
    void closeAll() { windows.clear(); }

    void forEach(const std::function<void(PianoRollEditor&, MidiClip&)>&);
    void reload(const MidiClip*);              // クリップの中身が外で変わった時 (Undo やタイムラインでのクォンタイズ)
    void showPlayhead(double secondsInSong);
    void repaint();
    // ステップ入力中のピアノロール (無ければ nullptr)
    PianoRollEditor* findStepInput(MidiClip** clip = nullptr);

private:
    juce::Component& mainScreen;
    juce::OwnedArray<PianoRollWindow> windows;
};
