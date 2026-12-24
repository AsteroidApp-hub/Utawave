// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "LiveMidi.h"
#include "PlaybackSnapshot.h"
#include "../MIDI/InternalSynth.h"
#include "../Tracks/Track.h"

void LiveMidi::preview(int track, int note, float velocity, bool on)
{
    const juce::ScopedLock sl(previewLock);
    previews.push_back({ track, note, velocity, on });
}

void LiveMidi::stopAllNotes() { preview(-1, -1, 0.0f, false); }

void LiveMidi::push(const juce::MidiMessage& m)
{
    const juce::ScopedLock sl(keyboardLock);
    if (played.capacity() < 600) played.reserve(600);   // 確保し直している間に、音のスレッドを待たせない
    // 機器が止まっていて受け取られない時は、溜めずに捨てる。離した知らせも消えるので、代わりに全部止めておく
    if (played.size() >= 512)
    {
        played.clear();
        for (int ch = 1; ch <= 16; ++ch) played.push_back(juce::MidiMessage::allNotesOff(ch));
    }
    played.push_back(m);
}

void LiveMidi::playPreviews(PlaybackSnapshot& snap)
{
    const juce::ScopedTryLock sl(previewLock);
    if (! sl.isLocked()) return;
    for (const auto& p : previews)
    {
        if (p.note < 0 && p.track < 0) { snap.stopAllNotes(); continue; }
        auto* syn = snap.synthOf(p.track);
        if (syn == nullptr)  continue;
        if (p.note < 0)      syn->allNotesOff();
        else if (p.on)       syn->noteOn(p.note, p.velocity);
        else                 syn->noteOff(p.note);
    }
    previews.clear();
}

void LiveMidi::takeKeyboardEvents()
{
    events.clear();
    const juce::ScopedTryLock sl(keyboardLock);
    if (! sl.isLocked()) return;
    for (const auto& m : played) events.addEvent(m, 0);
    played.clear();
}

void LiveMidi::receive(PlaybackSnapshot& snap, int targetNow)
{
    playPreviews(snap);
    takeKeyboardEvents();

    if (lastTarget != targetNow)   // 弾く先が変わった: 前のトラックで押している音を止める
    {
        if (auto* old = snap.synthOf(lastTarget)) old->allNotesOff();
        silence    = lastTarget;
        lastTarget = targetNow;
    }

    auto* syn = snap.synthOf(targetNow);
    if (syn == nullptr) return;

    // シンセが OFF のトラックでは鳴らし始めない (INS の音源と二重に鳴る)。止める方はいつでも渡す
    // (押したままシンセを OFF にした時に、鳴りっぱなしにしない)
    const auto* mp = snap.midiOf(targetNow);
    const bool synthOn = mp != nullptr && mp->track != nullptr && mp->track->isSynthEnabled();
    for (const auto meta : events)
    {
        const auto m = meta.getMessage();
        if      (m.isNoteOn())     { if (synthOn) syn->noteOn(m.getNoteNumber(), m.getFloatVelocity()); }
        else if (m.isNoteOff())    syn->noteOff(m.getNoteNumber());
        else if (m.isPitchWheel()) syn->setPitchWheel(m.getPitchWheelValue());
        else if (m.isAllNotesOff() || m.isAllSoundOff()) syn->allNotesOff();
    }
}
