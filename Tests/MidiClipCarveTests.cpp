// MidiClipCarve (MIDI クリップの切り出し / 範囲の置き換え) のテスト。
// タイムラインの範囲削除・コピー・貼り付け・複製と MIDI 録音の上書きが共用する。
#include <JuceHeader.h>
#include "../Source/MIDI/MidiClipCarve.h"
#include "../Source/Tracks/TrackManager.h"

namespace
{
class MidiClipCarveTests : public juce::UnitTest
{
public:
    MidiClipCarveTests() : juce::UnitTest("MidiClipCarve") {}

    static void putNote(MidiClip& c, int pitch, double on, double off)
    {
        auto a = juce::MidiMessage::noteOn(1, pitch, (juce::uint8) 100); a.setTimeStamp(on);
        auto b = juce::MidiMessage::noteOff(1, pitch);                    b.setTimeStamp(off);
        c.getSequence().addEvent(a);
        c.getSequence().addEvent(b);
        c.getSequence().updateMatchedPairs();
    }
    struct N { int pitch; double on, off; };
    static std::vector<N> notesOf(const juce::MidiMessageSequence& seq)
    {
        std::vector<N> out;
        for (int i = 0; i < seq.getNumEvents(); ++i)
        {
            const auto& m = seq.getEventPointer(i)->message;
            if (! m.isNoteOn()) continue;
            const int off = seq.getIndexOfMatchingKeyUp(i);
            out.push_back({ m.getNoteNumber(), m.getTimeStamp(),
                            off >= 0 ? seq.getEventPointer(off)->message.getTimeStamp() : m.getTimeStamp() });
        }
        return out;
    }

    void runTest() override
    {
        juce::AudioFormatManager fmt; fmt.registerBasicFormats();
        TrackManager tm(fmt);
        auto* t = tm.addTrack("M", false, -1, true);

        beginTest("makePiece: clamps notes to the piece, keeps CC inside, shifts to piece time");
        {
            MidiClip c(10.0, 4.0);
            putNote(c, 60, 0.5, 1.5);    // 10.5-11.5 (跨ぐ)
            putNote(c, 62, 2.0, 2.5);    // 12.0-12.5 (中)
            putNote(c, 64, 3.5, 3.9);    // 13.5-13.9 (外)
            auto cc = juce::MidiMessage::controllerEvent(1, 64, 127); cc.setTimeStamp(2.2);
            c.getSequence().addEvent(cc);
            const auto p = MidiClipCarve::makePiece(c, 11.0, 13.0);
            expectWithinAbsoluteError(p.startPos, 11.0, 1e-9, "piece start");
            expectWithinAbsoluteError(p.duration, 2.0, 1e-9, "piece duration");
            const auto ns = notesOf(p.sequence);
            expect(ns.size() == 2, "notes overlapping the piece are kept, outside dropped");
            if (ns.size() == 2)
            {
                expectWithinAbsoluteError(ns[0].on, 0.0, 1e-9, "straddling note clamped to piece start");
                expectWithinAbsoluteError(ns[0].off, 0.5, 1e-9, "straddling note keeps its end");
                expectWithinAbsoluteError(ns[1].on, 1.0, 1e-9, "inner note shifted to piece time");
            }
            int ccs = 0;
            for (int i = 0; i < p.sequence.getNumEvents(); ++i)
                if (p.sequence.getEventPointer(i)->message.isController()) ++ccs;
            expect(ccs == 1, "CC inside the piece is kept");
        }

        beginTest("carveRange: removes overlapped clips and keeps the parts outside the range");
        {
            auto* a = t->addMidiClip(0.0, 4.0);  putNote(*a, 60, 1.0, 3.0);
            auto* b = t->addMidiClip(8.0, 2.0);  putNote(*b, 62, 0.0, 1.0);   // 範囲外
            std::vector<MidiClip*> removes;
            std::vector<MidiClipCarve::NewMidiClip> adds;
            MidiClipCarve::carveRange(*t, 2.0, 3.0, removes, adds);
            expect(removes.size() == 1 && removes[0] == a, "only the overlapped clip is removed");
            expect(adds.size() == 2, "left and right pieces are kept");
            if (adds.size() == 2)
            {
                expectWithinAbsoluteError(adds[0].startPos, 0.0, 1e-9, "left piece start");
                expectWithinAbsoluteError(adds[0].duration, 2.0, 1e-9, "left piece ends at range start");
                expectWithinAbsoluteError(adds[1].startPos, 3.0, 1e-9, "right piece starts at range end");
                expectWithinAbsoluteError(adds[1].duration, 1.0, 1e-9, "right piece ends at clip end");
                expect(notesOf(adds[0].sequence).size() == 1, "note before the range survives (clamped)");
                expect(notesOf(adds[1].sequence).empty(), "note fully before range end does not leak into right piece");
            }
            // 範囲がクリップを覆うと断片は残らない / 接するだけなら触らない
            removes.clear(); adds.clear();
            MidiClipCarve::carveRange(*t, 7.5, 10.5, removes, adds);
            expect(removes.size() == 1 && removes[0] == b && adds.empty(), "fully covered clip is removed without pieces");
            removes.clear(); adds.clear();
            MidiClipCarve::carveRange(*t, 4.0, 8.0, removes, adds);
            expect(removes.empty(), "touching (no overlap) clips are left alone");
        }

        beginTest("carveRanges: one long clip across two ranges keeps only the parts outside both");
        {
            auto* t2 = tm.addTrack("M2", false, -1, true);
            auto* x = t2->addMidiClip(0.0, 10.0);
            putNote(*x, 60, 0.5, 9.5);
            auto* y = t2->addMidiClip(12.0, 2.0);   // 範囲の外
            juce::ignoreUnused(y);
            std::vector<MidiClip*> removes;
            std::vector<MidiClipCarve::NewMidiClip> adds;
            MidiClipCarve::carveRanges(*t2, { { 6.0, 8.0 }, { 2.0, 4.0 } }, removes, adds);
            expect(removes.size() == 1 && removes[0] == x, "only the long clip is removed");
            expect(adds.size() == 3, "three pieces outside both ranges");
            if (adds.size() == 3)
            {
                expectWithinAbsoluteError(adds[0].startPos, 0.0, 1e-9, "piece 1 start");
                expectWithinAbsoluteError(adds[0].duration, 2.0, 1e-9, "piece 1 ends at first range");
                expectWithinAbsoluteError(adds[1].startPos, 4.0, 1e-9, "piece 2 between ranges");
                expectWithinAbsoluteError(adds[1].duration, 2.0, 1e-9, "piece 2 ends at second range");
                expectWithinAbsoluteError(adds[2].startPos, 8.0, 1e-9, "piece 3 after ranges");
                expectWithinAbsoluteError(adds[2].duration, 2.0, 1e-9, "piece 3 ends at clip end");
            }
            // 隙間にあるクリップは消さない (範囲ごとに切り抜く)
            removes.clear(); adds.clear();
            auto* gap = t2->addMidiClip(20.0, 1.0);
            MidiClipCarve::carveRanges(*t2, { { 18.0, 19.0 }, { 22.0, 23.0 } }, removes, adds);
            expect(std::find(removes.begin(), removes.end(), gap) == removes.end(),
                   "a clip in the gap between ranges is left alone");
        }
    }
};

static MidiClipCarveTests midiClipCarveTests;
}
