// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "PianoRollWindows.h"

PianoRollEditor* PianoRollWindows::open(MidiClip& clip, const juce::String& name, double bpm, double playhead)
{
    for (auto* w : windows)
        if (w->getClip() == &clip) { w->toFront(true); return nullptr; }

    const double inClip = playhead - clip.getStartPosition();
    auto* window = windows.add(new PianoRollWindow(clip, name, bpm, inClip >= 0.0 && inClip <= clip.getDuration() ? inClip : 0.0, mainScreen));
    window->onClose = [this, window] { windows.removeObject(window); };
    return window->getEditor();
}

void PianoRollWindows::closeFor(const MidiClip* clip)
{
    for (int i = windows.size(); --i >= 0;)
        if (windows[i]->getClip() == clip) windows.remove(i);
}

void PianoRollWindows::forEach(const std::function<void(PianoRollEditor&, MidiClip&)>& fn)
{
    for (auto* w : windows) fn(*w->getEditor(), *w->getClip());
}

void PianoRollWindows::reload(const MidiClip* clip)
{
    forEach([clip](PianoRollEditor& editor, MidiClip& shown) { if (&shown == clip) editor.reloadNotesFromClip(); });
}

void PianoRollWindows::showPlayhead(double secondsInSong)
{
    forEach([secondsInSong](PianoRollEditor& editor, MidiClip& clip) { editor.setPlayheadPosition(secondsInSong - clip.getStartPosition()); });
}

void PianoRollWindows::repaint()
{
    forEach([](PianoRollEditor& editor, MidiClip&) { editor.repaint(); });
}

PianoRollEditor* PianoRollWindows::findStepInput(MidiClip** clip)
{
    for (auto* w : windows)
        if (w->getEditor()->isStepInputActive())
        {
            if (clip != nullptr) *clip = w->getClip();
            return w->getEditor();
        }
    return nullptr;
}
