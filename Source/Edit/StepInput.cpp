// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "StepInput.h"

void StepInput::start(double from)
{
    on = true;
    heldKeys.clear();
    if (! lengthChosen && edit.grid.on()) stepLength = edit.grid.mode;
    // 線へ寄せてクリップの外へ出ると 1 つも置けないので、寄せた後にも範囲に収める
    at = juce::jlimit(0.0, edit.endSecs(), edit.grid.snap(juce::jlimit(0.0, edit.endSecs(), from)));
}

void StepInput::stop()
{
    on = false;
    heldKeys.clear();
}

void StepInput::moveTo(double secs)
{
    at = juce::jlimit(0.0, edit.endSecs(), secs);
    if (onMoved) onMoved();
}

void StepInput::step(bool forward)
{
    if (forward) moveTo(afterStep(at));
    else         moveTo(edit.grid.advance(at, -edit.grid.beatsOf(stepLength, at - 0.001)));   // 1/1 は手前の小節の長さ
}

void StepInput::note(int pitch, float velocity, bool isOn)
{
    if (! on) return;
    if (! isOn)
    {
        // 始める前から押していた鍵を離しただけでは進めない
        if (heldKeys.erase(pitch) > 0 && heldKeys.empty()) moveTo(afterStep(chordAt));
        return;
    }
    if (heldKeys.empty())
    {
        chordAt = at;
        edit.selected.clear();   // 新しい和音を選び直す
    }
    heldKeys.insert(pitch);

    // クリップの終わりに着いたら、次の小節線まで延ばして置き続ける (後ろのクリップの頭まで)
    edit.begin();
    const double end = afterStep(chordAt);
    edit.extendClipTo(end);
    if (chordAt >= edit.clip.getDuration() - NoteEditor::kShortestSecs) return;
    MidiNote n;
    n.pitch    = juce::jlimit(0, NoteEditor::kHighestPitch, pitch);
    n.velocity = juce::jlimit(0.05f, 1.0f, velocity);
    n.start    = chordAt;
    n.length   = juce::jmax(NoteEditor::kShortestSecs, juce::jmin(end, edit.clip.getDuration()) - chordAt);
    edit.add(n);
    edit.store();
    edit.redraw();
}
