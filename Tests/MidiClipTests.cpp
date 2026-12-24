// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — MidiClip 編集 op のユニットテスト
//
// 純粋・ヘッダオンリー。ピアノロールで毎回走る基礎演算:
//   getNoteRange (note-on の min/max・空 -> {60,72})
//   setChannel [0,15] クランプ
// ExportEngineTests.cpp が main() を持つので静的インスタンスを置くだけ。expect は ASCII。

#include <JuceHeader.h>
#include "../Source/Tracks/MidiClip.h"

namespace
{
void addNote(MidiClip& clip, int note, int vel, double onSec = 0.0, double offSec = 0.5)
{
    auto& seq = clip.getSequence();
    seq.addEvent(juce::MidiMessage::noteOn (1, note, (juce::uint8) vel), onSec);
    seq.addEvent(juce::MidiMessage::noteOff(1, note),                    offSec);
}

class MidiClipTests : public juce::UnitTest
{
public:
    MidiClipTests() : juce::UnitTest("MidiClip (edit ops)") {}

    void runTest() override
    {
        beginTest("appendPlayableEvents: only what is inside the clip sounds");
        {
            MidiClip c(10.0, 2.0);
            auto add = [&c](int note, double on, double off)
            {
                auto a = juce::MidiMessage::noteOn(1, note, (juce::uint8) 100); a.setTimeStamp(on);
                auto b = juce::MidiMessage::noteOff(1, note);                   b.setTimeStamp(off);
                c.getSequence().addEvent(a);
                c.getSequence().addEvent(b);
            };
            add(60, 0.5, 1.0);    // 中
            add(62, 1.5, 3.0);    // 終わりをまたぐ → 2.0 で止める
            add(64, 2.5, 3.0);    // 外 (右端を縮めて隠れた)
            add(65, -1.0, 0.5);   // 外 (左端を縮めて隠れた)
            auto cc = juce::MidiMessage::controllerEvent(1, 1, 64); cc.setTimeStamp(2.2);
            c.getSequence().addEvent(cc);
            c.getSequence().updateMatchedPairs();

            std::vector<juce::MidiMessage> out;
            c.appendPlayableEvents(out, c.getStartPosition());
            expectEquals((int) out.size(), 4, "two notes, on and off each");
            int on62 = -1, off62 = -1;
            for (int i = 0; i < (int) out.size(); ++i)
            {
                expect(out[(size_t) i].getNoteNumber() == 60 || out[(size_t) i].getNoteNumber() == 62, "only the visible notes");
                if (out[(size_t) i].getNoteNumber() == 62) (out[(size_t) i].isNoteOn() ? on62 : off62) = i;
            }
            expect(on62 >= 0 && off62 > on62, "note-off follows its note-on");
            if (off62 >= 0) expect(std::abs(out[(size_t) off62].getTimeStamp() - 12.0) < 1.0e-9, "stopped at the clip end");
        }

        beginTest("repeated notes: the end of one never lands after the start of the next");
        {
            auto on  = [](int note, double t) { return juce::MidiMessage::noteOn (1, note, (juce::uint8) 90).withTimeStamp(t); };
            auto off = [](int note, double t) { return juce::MidiMessage::noteOff(1, note).withTimeStamp(t); };
            const double late = std::nextafter(1.0, 2.0);   // 計算の端数でわずかに遅れた終わり
            // 2 つ目のクリップの音が先に並んでいても、時刻順に直す
            std::vector<juce::MidiMessage> ev { on(60, 1.0), off(60, 2.0), on(60, 0.5), off(60, late),
                                                on(64, 0.5), off(64, late), on(62, 0.0), off(62, 3.0), on(62, 2.5), off(62, 4.0) };
            juce::MidiMessageSequence seq;
            MidiNotes::writeTo(seq, ev);
            auto length = [&seq](int note, double start)
            {
                for (int i = 0; i < seq.getNumEvents(); ++i)
                {
                    const auto& m = seq.getEventPointer(i)->message;
                    if (m.isNoteOn() && m.getNoteNumber() == note && std::abs(m.getTimeStamp() - start) < 1.0e-9)
                        return seq.getTimeOfMatchingKeyUp(i) - start;
                }
                return -1.0;
            };
            expectEquals(seq.getNumEvents(), 10, "no event added or lost");
            expectWithinAbsoluteError(length(60, 0.5), 0.5, 1.0e-9, "first repeated note");
            expectWithinAbsoluteError(length(60, 1.0), 1.0, 1.0e-9, "second repeated note keeps its length");
            expectWithinAbsoluteError(length(64, 0.5), 0.5, 1.0e-9, "another pitch is untouched");
            expectWithinAbsoluteError(length(62, 0.0), 2.5, 1.0e-9, "an overlapping note stops where the next one starts");
            expectWithinAbsoluteError(length(62, 2.5), 1.5, 1.0e-9, "and the next one keeps its length");
        }

        testNoteRange();
        testChannel();
    }

    // ── ノート範囲 ──
    void testNoteRange()
    {
        beginTest("getNoteRange: min/max of note-ons; empty -> {60,72}");
        MidiClip empty(0.0, 4.0);
        int lo, hi; empty.getNoteRange(lo, hi);
        expect(lo == 60 && hi == 72, "empty sequence -> {60,72}");

        MidiClip clip(0.0, 4.0);
        addNote(clip, 48, 100);
        addNote(clip, 72, 100);
        addNote(clip, 60, 100);
        clip.getNoteRange(lo, hi);
        expect(lo == 48 && hi == 72, "min=48, max=72");
    }

    // ── チャンネル ──
    void testChannel()
    {
        beginTest("setChannel: [0,15] clamp");
        MidiClip clip(0.0, 4.0);
        clip.setChannel(5);  expect(clip.getChannel() == 5, "channel set to 5");
        clip.setChannel(20); expect(clip.getChannel() == 15, "channel clamps to 15");
        clip.setChannel(-3); expect(clip.getChannel() == 0,  "channel clamps to 0");
    }
};

static MidiClipTests midiClipTests;
}
