// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "MidiClipCommands.h"
#include "../MIDI/MidiRecorder.h"
#include <algorithm>

namespace
{
using NewMidiClip = ClipEditor::NewMidiClip;

NewMidiClip likeClip(const MidiClip& c, double start, double duration)   // 名前・色・チャンネルを引き継いだ空のクリップ
{
    NewMidiClip made;
    made.startPos = start;
    made.duration = duration;
    made.name     = c.getName();
    made.colour   = c.getColour();
    made.channel  = c.getChannel();
    return made;
}

struct Note   // クリップの先頭からの秒
{
    const juce::MidiMessage& on;
    double start, end;
};

// ノートは onNote、それ以外 (CC やピッチベンド) は onOther へ、並びの順に渡す
template <typename OnNote, typename OnOther>
void forEachEvent(const juce::MidiMessageSequence& seq, OnNote&& onNote, OnOther&& onOther)
{
    for (int i = 0; i < seq.getNumEvents(); ++i)
    {
        const auto& m = seq.getEventPointer(i)->message;
        if (m.isNoteOff()) continue;                        // ノートの終わりは、始まりと一緒に渡す
        if (! m.isNoteOn()) { onOther(m); continue; }
        const int off = seq.getIndexOfMatchingKeyUp(i);
        onNote(Note { m, m.getTimeStamp(), off >= 0 ? seq.getEventPointer(off)->message.getTimeStamp() : m.getTimeStamp() + 0.25 }, off);
    }
}

std::pair<juce::MidiMessage, juce::MidiMessage> noteAt(const juce::MidiMessage& m, double start, double end)
{
    auto on  = juce::MidiMessage::noteOn (m.getChannel(), m.getNoteNumber(), m.getFloatVelocity());
    auto off = juce::MidiMessage::noteOff(m.getChannel(), m.getNoteNumber());
    on.setTimeStamp(start);
    off.setTimeStamp(end);
    return { on, off };
}
}

void MidiClipCommands::split(EditSession& s, Track& track, MidiClip& clip, double at)
{
    const double start = clip.getStartPosition(), end = clip.getEndPosition();
    if (at <= start + 1e-4 || at >= end - 1e-4) return;   // 端すぎる
    const double cut = at - start;
    auto left = likeClip(clip, start, cut), right = likeClip(clip, at, end - at);

    const auto put = [](NewMidiClip& to, const juce::MidiMessage& m, double from, double until)
    {
        if (until - from <= 0.001) return;
        const auto [on, off] = noteAt(m, from, until);
        to.sequence.addEvent(on);
        to.sequence.addEvent(off);
    };
    forEachEvent(clip.getSequence(),
        [&](const Note& n, int)   // またがるノートは左側だけに残し、切り口で止める
        {
            if (n.start < cut) put(left,  n.on, n.start,       juce::jmin(n.end, cut));
            else               put(right, n.on, n.start - cut, n.end - cut);
        },
        [&](const juce::MidiMessage& m)
        {
            auto copy = m;
            if (m.getTimeStamp() < cut - 1.0e-6) { left.sequence.addEvent(copy); return; }
            copy.setTimeStamp(juce::jmax(0.0, m.getTimeStamp() - cut));
            right.sequence.addEvent(copy);
        });
    left.sequence.updateMatchedPairs();
    right.sequence.updateMatchedPairs();

    s.selection.clear();   // 元のクリップは消えるので、先に選択を外す
    s.edit.replaceMidi(track, { &clip }, { std::move(left), std::move(right) });
}

void MidiClipCommands::merge(EditSession& s, Track& track)
{
    std::vector<MidiClip*> clips;
    for (auto& r : s.selection.midi()) if (r.track == &track) clips.push_back(r.clip);
    if (clips.size() < 2) return;
    std::sort(clips.begin(), clips.end(),
              [](const MidiClip* a, const MidiClip* b) { return a->getStartPosition() < b->getStartPosition(); });

    const double start = clips.front()->getStartPosition();
    double end = start;
    std::vector<juce::MidiMessage> events;
    for (auto* c : clips)
    {
        end = juce::jmax(end, c->getEndPosition());
        c->appendPlayableEvents(events, c->getStartPosition() - start);   // 鳴っている分だけ (端を縮めて隠れたノートを復活させない)
    }
    auto merged = likeClip(*clips.front(), start, end - start);
    MidiNotes::writeTo(merged.sequence, std::move(events));

    s.selection.clear();
    s.edit.replaceMidi(track, std::move(clips), { std::move(merged) });
}

void MidiClipCommands::quantize(EditSession& s, MidiClip& clip, const Snap& snap)
{
    const double start = clip.getStartPosition(), length = clip.getDuration();
    const auto&  seq   = clip.getSequence();
    std::vector<juce::MidiMessage> events;
    bool changed = false;
    forEachEvent(seq,
        [&](const Note& n, int offIndex)
        {
            if (n.start < 0.0 || n.start >= length)   // 端を縮めて隠れたノートは触らない (中へ寄せると鳴り出してしまう)
            {
                events.push_back(n.on);
                if (offIndex >= 0) events.push_back(seq.getEventPointer(offIndex)->message);
                return;
            }
            // 吸着は曲の中の位置で行う (途中のテンポ / 拍子の変更にも合う)
            const double at   = juce::jlimit(0.0, juce::jmax(0.0, length - 0.01), snap(start + n.start) - start);
            const double held = juce::jmax(0.01, juce::jmin(n.end - n.start, length - at));
            changed = changed || std::abs(at - n.start) > 1e-9;
            const auto [on, off] = noteAt(n.on, at, at + held);
            events.push_back(on);
            events.push_back(off);
        },
        [&](const juce::MidiMessage& m) { events.push_back(m); });
    if (! changed) return;   // もうグリッドの上にある

    juce::MidiMessageSequence before, after;
    before.addSequence(seq, 0.0);
    MidiNotes::writeTo(after, std::move(events));
    s.edit.begin();
    s.edit.recordMidiNotes(clip, std::move(before), std::move(after));
}

bool MidiClipCommands::placeRecorded(EditSession& s, Track& track, const std::vector<juce::MidiMessage>& events, double stopPos,
                                     const Bars& barsAround, ClipEditor::Step step)
{
    double firstOn = 0.0, lastEnd = 0.0;
    if (! MidiRecorder::noteSpan(events, stopPos, firstOn, lastEnd)) return false;   // ノートが無ければ作らない (CC だけの録音)
    firstOn = juce::jmax(0.0, firstOn);
    const auto [start, end] = barsAround(firstOn, juce::jmax(lastEnd, firstOn + 0.01));
    if (end <= start + 1e-6) return false;

    NewMidiClip made;
    made.startPos = start;
    made.duration = end - start;
    made.name     = track.getName();
    made.sequence = MidiRecorder::buildClipSequence(events, start, end, stopPos);
    s.selection.clear();   // 置き換えられて消えるクリップを指したままにしない
    std::vector<NewMidiClip> list;
    list.push_back(std::move(made));
    s.edit.placeMidi(track, std::move(list), step);
    return true;
}
