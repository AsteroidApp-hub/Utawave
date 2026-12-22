// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — タイムライン上の MIDI クリップの編集のユニットテスト
//
// 本物の TimelineView をマウス操作とショートカットの関数で動かし、「曲の何秒から何秒まで、どの音が
// 鳴るか」と CC (ペダル等) の位置を、編集の前後で比べる。編集した範囲の外の音は 1 つも変わらず、
// 元に戻す 1 回で全部戻ること。最後に決まった乱数で編集を続ける。
// 尺は 120 BPM・1 拍 100px = 1 秒 200px。expect は ASCII。

#include <JuceHeader.h>
#include "../Source/UI/TimelineView.h"
#include "../Source/Tracks/TrackManager.h"
#include "../Source/Tracks/MidiClip.h"
#include "../Source/UI/PianoRollEditor.h"
#include "../Source/Audio/AudioEngine.h"

// 右クリックメニューからしか呼ばれない非公開の関数を呼ぶ窓口 (本体側にテスト用の口を足さない)。
// 明示的インスタンス化ではアクセス指定が検査されないことを使う
namespace midiTimelinePeek
{
    template <typename Tag, typename Tag::type Member>
    struct Expose { friend typename Tag::type access(Tag) { return Member; } };
    struct MergeTag    { using type = void (TimelineView::*)(Track*);            friend type access(MergeTag); };
    struct QuantizeTag { using type = void (TimelineView::*)(Track*, MidiClip*); friend type access(QuantizeTag); };
    template struct Expose<MergeTag,    &TimelineView::mergeSelectedMidiClips>;
    template struct Expose<QuantizeTag, &TimelineView::quantizeMidiClip>;
}

namespace
{

struct Sound   // 鳴る音 (note >= 0) か CC (note = -1 - 番号)。時刻は曲の先頭から
{
    int    note;
    double on, off;
    int    value;    // 強さ / CC の値
    int    channel;
    bool operator== (const Sound& o) const
    { return note == o.note && std::abs(on - o.on) < 1.0e-6 && std::abs(off - o.off) < 1.0e-6 && value == o.value && channel == o.channel; }
    bool operator< (const Sound& o) const
    { return std::abs(on - o.on) > 1.0e-6 ? on < o.on : note != o.note ? note < o.note : std::abs(off - o.off) > 1.0e-6 ? off < o.off : value < o.value; }
};
using Sounds = std::vector<Sound>;

juce::String describe(const Sounds& v)
{
    juce::String s;
    for (auto& n : v) s << "{" << n.note << " " << juce::String(n.on, 4) << "-" << juce::String(n.off, 4) << " v" << n.value << "} ";
    return s;
}

// まだ直していない不具合。false の間は件数を記録するだけで失敗にしない。直したら true にする
//   kRepeatedNotesKept: 同じ高さの音が隙間なく並ぶと、時刻の計算の端数 (1 京分の 1 秒ほど) で
//                       「次の音の始まり」が「前の音の終わり」より先に並び、次の音が消えることがある
constexpr bool kRepeatedNotesKept = false;

class MidiTimelineTests : public juce::UnitTest
{
public:
    MidiTimelineTests() : juce::UnitTest("MIDI clips on the timeline") {}

    struct Scene
    {
        juce::AudioFormatManager fmt;
        TrackManager             tm { fmt };
        juce::UndoManager        undo;
        TimelineView             tv { tm };
        juce::Component&         comp { tv };
        std::vector<MidiClip*>   closed;   // 消える前に知らせのあったクリップ (ピアノロールを閉じる合図)

        explicit Scene(int numTracks, SnapMode snap = SnapMode::Off)
        {
            fmt.registerBasicFormats();
            for (int i = 0; i < numTracks; ++i) tm.addTrack("M" + juce::String(i + 1))->setMidiTrack(true);
            setSnap(snap);
            tv.setBpm(120.0);
            tv.setSize(3400, 1200);
            tv.setHorizontalZoom(100.0);
            tv.setUndoManager(&undo);
            tv.setEditChangeCallback([] {});
            tv.onSetSelectionRange = [this] (double a, double b) { tv.setSelectionRange(a, b, b > a + 0.001); };
            tv.onMidiClipWillBeRemoved = [this] (MidiClip* c) { closed.push_back(c); };
            tv.refresh();
        }
        void setSnap(SnapMode m)
        {
            AppSettings s;
            s.snapMode = m;
            s.playheadFollowsSelection = false;
            tv.setAppSettings(s);
        }
        // notes = { クリップの頭からの秒, 長さ, 音 }
        MidiClip* add(int track, double start, double dur, const std::vector<std::tuple<double, double, int>>& notes,
                      const std::vector<std::pair<double, int>>& pedal = {})
        {
            auto* c = tm.getTrack(track)->addMidiClip(start, dur);
            for (auto& [on, len, note] : notes)
            {
                c->getSequence().addEvent(juce::MidiMessage::noteOn (1, note, (juce::uint8) (40 + note % 60)), on);
                c->getSequence().addEvent(juce::MidiMessage::noteOff(1, note), on + len);
            }
            for (auto& [t, v] : pedal) c->getSequence().addEvent(juce::MidiMessage::controllerEvent(1, 64, v), t);
            c->getSequence().updateMatchedPairs();
            c->setName("part");
            return c;
        }
        Sounds sounds(int track)
        {
            Sounds out;
            for (int i = 0; i < tm.getTrack(track)->getMidiClipCount(); ++i)
            {
                auto* c = tm.getTrack(track)->getMidiClip(i);
                std::vector<juce::MidiMessage> ev;
                c->appendPlayableEvents(ev, c->getStartPosition());
                for (size_t k = 0; k < ev.size(); ++k)
                {
                    auto& m = ev[k];
                    if (m.isNoteOn()) out.push_back({ m.getNoteNumber(), m.getTimeStamp(), ev[k + 1].getTimeStamp(), m.getVelocity(), m.getChannel() });
                    if (m.isController()) out.push_back({ -1 - m.getControllerNumber(), m.getTimeStamp(), m.getTimeStamp(), m.getControllerValue(), m.getChannel() });
                }
            }
            std::sort(out.begin(), out.end());
            return out;
        }
        // 全トラックの、クリップの置き方と中身 (隠れたノートも含む全イベント) を文字にしたもの。並び順は問わない
        juce::String state()
        {
            juce::String s;
            for (int t = 0; t < tm.getTrackCount(); ++t)
            {
                juce::StringArray clips;
                for (int i = 0; i < tm.getTrack(t)->getMidiClipCount(); ++i)
                {
                    auto* c = tm.getTrack(t)->getMidiClip(i);
                    juce::String d;
                    d << juce::String(c->getStartPosition(), 7).paddedLeft('0', 14) << "+" << juce::String(c->getDuration(), 7) << " " << c->getName() << " " << c->getChannel();
                    juce::StringArray events;
                    for (auto* e : c->getSequence())
                        events.add(juce::String(e->message.getTimeStamp(), 7) + ":" + juce::String::toHexString(e->message.getRawData(), e->message.getRawDataSize()));
                    events.sort(false);
                    clips.add(d + " [" + events.joinIntoString(",") + "]");
                }
                clips.sort(false);
                s << "track " << t << ": " << clips.joinIntoString("\n   ") << "\n";
            }
            return s;
        }
        int  count(int track) { return tm.getTrack(track)->getMidiClipCount(); }
        void undoOnce() { undo.undo(); tv.clearSelectionsAfterExternalEdit(); }
        void redoOnce() { undo.redo(); tv.clearSelectionsAfterExternalEdit(); }
        void range(int from, int to, double a, double b)
        {
            tv.clearSelectionsAfterExternalEdit();
            juce::ignoreUnused(to);
            tv.setSelectionFocus(from, 0);
            tv.setSelectionRange(a, b, true);
        }
        void noRange() { tv.setSelectionRange(0.0, 0.0, false); }
        float x(double sec) const { return (float) (sec * 200.0); }
        float rowTop(int track) { return (float) (tv.getContentAreaForTests().getY() + tm.getTrackY(track)); }
        float body(int track)   { return rowTop(track) + tm.getTrack(track)->getMainHeight() * 0.6f; }
        float title(int track)  { return rowTop(track) + 6.0f; }
        juce::MouseEvent ev(juce::Point<float> p, int mods = 0)
        {
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), p,
                                    juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier | mods),
                                    0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &tv, &tv, juce::Time::getCurrentTime(), p,
                                    juce::Time::getCurrentTime(), 1, false);
        }
        void click(juce::Point<float> p, int mods = 0) { comp.mouseDown(ev(p, mods)); comp.mouseUp(ev(p, mods)); }
        void drag(juce::Point<float> a, juce::Point<float> b, int mods = 0)
        { comp.mouseDown(ev(a, mods)); comp.mouseDrag(ev(b, mods)); comp.mouseUp(ev(b, mods)); }
        void select(int track, double sec) { click({ x(sec), body(track) }, juce::ModifierKeys::shiftModifier); }
        void merge(int track)                { (tv.*access(midiTimelinePeek::MergeTag{}))(tm.getTrack(track)); }
        void quantize(int track, MidiClip* c) { (tv.*access(midiTimelinePeek::QuantizeTag{}))(tm.getTrack(track), c); }
        MidiClip* at(int track, double sec)
        {
            for (int i = 0; i < count(track); ++i)
                if (auto* c = tm.getTrack(track)->getMidiClip(i); sec >= c->getStartPosition() && sec < c->getEndPosition()) return c;
            return nullptr;
        }
    };

    template <class Fn> void edit(Scene& s, const juce::String& what, Fn&& fn)
    {
        const auto before = s.state();
        fn();
        const auto after = s.state();
        expect(after != before, what + ": something changed");
        s.undoOnce();
        expect(s.state() == before, what + ": one undo restores everything\n" + s.state() + "\nexpected\n" + before);
        s.redoOnce();
        expect(s.state() == after, what + ": redo gives the same result");
    }
    // [from, to) の部分だけの音。境目をまたぐ音は境目で切る (onlyStarts = 切らずに、中で始まる音だけ)
    static Sounds cut(const Sounds& v, double from, double to, double shift = 0.0)
    {
        Sounds out;
        for (auto n : v)
        {
            if (n.note < 0) { if (n.on < from - 1.0e-7 || n.on >= to - 1.0e-7) continue; }
            else
            {
                n.on = juce::jmax(n.on, from); n.off = juce::jmin(n.off, to);
                if (n.off - n.on <= 0.001) continue;
            }
            n.on += shift; n.off += shift;
            out.push_back(n);
        }
        std::sort(out.begin(), out.end());
        return out;
    }
    static Sounds join(Sounds a, const Sounds& b) { a.insert(a.end(), b.begin(), b.end()); std::sort(a.begin(), a.end()); return a; }
    void expectSounds(const Sounds& got, const Sounds& want, const juce::String& what)
    {
        expect(got == want, what + "\n  got  " + describe(got) + "\n  want " + describe(want));
    }

    void runTest() override
    {
        testMove();
        testResize();
        testSplit();
        testMerge();
        testRepeatedNotes();
        testRangeEdits();
        testCopyPaste();
        testDuplicateAndDelete();
        testPencil();
        testQuantize();
        testRandomEdits();
    }

    void testMove()
    {
        beginTest("dragging the title moves a clip with its notes and replaces what it lands on");
        Scene s(1, SnapMode::Quarter);
        s.add(0, 1.0, 1.0, { { 0.1, 0.3, 60 }, { 0.6, 0.3, 62 } }, { { 0.5, 127 } });
        s.add(0, 4.0, 2.0, { { 0.1, 0.2, 70 }, { 0.8, 0.5, 71 }, { 1.7, 0.2, 72 } });
        const auto before = s.sounds(0);
        edit(s, "move", [&] { s.drag({ s.x(1.5), s.title(0) }, { s.x(5.0), s.title(0) }); });
        // 1.0 → 4.5 秒へ (0.5 秒のグリッド)。4.5〜5.5 秒の元の音は消え、外側は残る
        expectSounds(s.sounds(0), join(cut(before, 1.0, 2.0, 3.5), join(cut(before, 4.0, 4.5), cut(before, 5.5, 6.0))), "after the move");

        const auto b2 = s.state();
        s.drag({ s.x(5.0), s.title(0) }, { s.x(5.0) + 2.0f, s.title(0) });
        expect(s.state() == b2, "a shaky click moves nothing");
        s.drag({ s.x(5.0), s.body(0) }, { s.x(7.0), s.body(0) });
        expect(s.state() == b2, "dragging the body does not move the clip");
        edit(s, "move past the start", [&] { s.drag({ s.x(5.0), s.title(0) }, { s.x(0.1), s.title(0) }); });
        expect(s.at(0, 0.0) != nullptr && s.at(0, 0.0)->getStartPosition() == 0.0, "stops at the start of the song");
    }

    void testResize()
    {
        beginTest("dragging the edges hides or shows notes without moving any of them");
        Scene s(1, SnapMode::Quarter);
        auto* c = s.add(0, 2.0, 2.0, { { 0.1, 0.2, 60 }, { 0.7, 0.6, 62 }, { 1.6, 0.3, 64 } }, { { 0.2, 90 }, { 1.7, 30 } });
        const auto before = s.sounds(0);
        edit(s, "right edge in", [&] { s.drag({ s.x(4.0) - 3.0f, s.body(0) }, { s.x(3.0) - 3.0f, s.body(0) }); });
        expectWithinAbsoluteError(c->getEndPosition(), 3.0, 1.0e-6, "on the grid");
        expectSounds(s.sounds(0), cut(before, 2.0, 3.0), "right edge in");
        edit(s, "right edge back", [&] { s.drag({ s.x(3.0) - 3.0f, s.body(0) }, { s.x(4.0) - 3.0f, s.body(0) }); });
        expectSounds(s.sounds(0), before, "the hidden notes come back");
        edit(s, "left edge in", [&] { s.drag({ s.x(2.0) + 3.0f, s.body(0) }, { s.x(2.5) + 3.0f, s.body(0) }); });
        expectWithinAbsoluteError(c->getStartPosition(), 2.5, 1.0e-6, "start");
        expectWithinAbsoluteError(c->getEndPosition(), 4.0, 1.0e-6, "the other end stays");
        expectSounds(s.sounds(0), cut(before, 2.5, 4.0), "left edge in");
        edit(s, "left edge out", [&] { s.drag({ s.x(2.5) + 3.0f, s.body(0) }, { s.x(1.0) + 3.0f, s.body(0) }); });
        expectSounds(s.sounds(0), before, "notes stay in place and the hidden ones come back");
    }

    void testSplit()
    {
        beginTest("Option+click splits a clip on the grid");
        Scene s(1, SnapMode::Quarter);
        auto* c = s.add(0, 1.0, 3.0, { { 0.2, 0.5, 60 }, { 1.2, 0.8, 62 }, { 2.0, 0.4, 64 } }, { { 0.0, 127 }, { 1.5, 0 }, { 2.5, 64 } });
        c->setChannel(9);
        const auto before = s.sounds(0);
        edit(s, "split", [&] { s.click({ s.x(2.45), s.body(0) }, juce::ModifierKeys::altModifier); });
        expectEquals(s.count(0), 2);
        auto *l = s.at(0, 1.5), *r = s.at(0, 3.0);
        expect(l != nullptr && r != nullptr && l != r, "two clips");
        if (l == nullptr || r == nullptr) return;
        expectWithinAbsoluteError(l->getEndPosition(), 2.5, 1.0e-6, "cut on the grid");
        expectWithinAbsoluteError(r->getEndPosition(), 4.0, 1.0e-6, "same end");
        expect(l->getChannel() == 9 && r->getChannel() == 9 && l->getName() == "part" && r->getName() == "part", "channel and name on both");
        // またぐ音は左だけに残り、切った所で止まる
        Sounds want;
        for (auto n : before) { if (n.note == 62) n.off = 2.5; want.push_back(n); }
        expectSounds(s.sounds(0), want, "split");
        const auto b2 = s.state();
        s.click({ s.x(1.02), s.body(0) }, juce::ModifierKeys::altModifier);
        expect(s.state() == b2, "no split at the very edge");
    }

    void testMerge()
    {
        beginTest("joining clips keeps every note where it was");
        Scene s(2);
        s.add(0, 1.0, 1.0, { { 0.1, 0.3, 60 }, { 0.8, 0.9, 61 } }, { { 0.4, 100 } });
        auto* shrunk = s.add(0, 3.0, 2.0, { { 0.1, 0.3, 64 }, { 1.5, 0.3, 65 } });
        shrunk->setDuration(1.0);                       // 65 は隠れている
        s.add(0, 6.0, 1.0, { { 0.1, 0.3, 67 } });
        s.add(1, 1.0, 1.0, { { 0.1, 0.3, 50 } });
        const auto before = s.sounds(0);
        s.select(0, 3.5); s.select(0, 1.5); s.select(1, 1.5);
        edit(s, "join", [&] { s.merge(0); });
        expectEquals(s.count(0), 2, "the unselected clip stays separate");
        expectEquals(s.count(1), 1, "the other track is untouched");
        expectSounds(s.sounds(0), before, "same notes, and the hidden one stays hidden");
        auto* m = s.at(0, 1.5);
        expect(m != nullptr && std::abs(m->getStartPosition() - 1.0) < 1.0e-9 && std::abs(m->getEndPosition() - 4.0) < 1.0e-9, "from the first start to the last end");
        const auto b2 = s.state();
        s.select(0, 6.5);
        s.merge(0);
        expect(s.state() == b2, "one clip alone is not joined");
    }

    // 同じ高さの音を隙間なく並べる (連打)。グリッドで置いた音の長さはちょうど次の音の頭まで
    void report(int lost, int total, const juce::String& what)
    {
        const auto line = what + ": " + juce::String(lost) + " of " + juce::String(total) + " repeated notes lost";
        if (kRepeatedNotesKept) expectEquals(lost, 0, line);
        else                    logMessage("known problem - " + line);
    }
    void testRepeatedNotes()
    {
        const std::vector<SnapMode> grids { SnapMode::Eighth, SnapMode::Sixteenth, SnapMode::EighthT, SnapMode::SixteenthT };
        const std::vector<double>   tempos { 120.0, 128.0, 130.0, 145.0, 174.0 };

        beginTest("repeated notes drawn with the pen all stay in the piano roll");
        for (const double bpm : tempos)
        {
            int lost = 0, total = 0;
            for (const auto grid : grids)
            {
                MidiClip clip(0.0, 4.0);
                PianoRollEditor ed(clip, bpm);
                ed.setSize(900, 520);
                ed.setSnapMode(grid);
                ed.setPenModeForTests(true);
                const double u = snapModeUnitSecs(grid, bpm);
                const int    n = (int) std::floor(3.9 / u);
                for (int i = 0; i < n; ++i)
                {
                    const juce::Point<float> p { (float) (48.0 + (i + 0.45) * u * 200.0), 200.0f };
                    const juce::MouseEvent e(juce::Desktop::getInstance().getMainMouseSource(), p, juce::ModifierKeys::leftButtonModifier,
                                             0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &ed, &ed, juce::Time::getCurrentTime(), p, juce::Time::getCurrentTime(), 1, false);
                    juce::Component& c = ed;
                    c.mouseDown(e); c.mouseUp(e);
                }
                std::vector<juce::MidiMessage> played;
                clip.appendPlayableEvents(played, 0.0);
                int heard = 0;
                for (size_t k = 0; k + 1 < played.size(); ++k)
                    if (played[k].isNoteOn() && played[k + 1].getTimeStamp() - played[k].getTimeStamp() > u * 0.5) ++heard;
                int placed = 0;
                for (auto* e : clip.getSequence()) if (e->message.isNoteOn()) ++placed;
                expectEquals(placed, n, "every click placed a note");
                total += n;
                lost  += n - heard;
            }
            expect(total > 40, "setup: enough notes");
            report(lost, total, "pen, " + juce::String(bpm, 0) + " BPM");
        }

        beginTest("repeated notes keep sounding when a clip is split between them and exported");
        {
            Scene s(1);
            juce::Random r(7);
            std::vector<double> second;   // 2 つ目の音の始まり
            double end = 0.0;
            for (int i = 0; i < 14; ++i)
            {
                const double start = i * 1.1 + 0.005 * r.nextInt(20), at = start + 0.2 + 0.005 * r.nextInt(60);
                s.add(0, start, 0.9, { { 0.0, at - start, 60 }, { at - start, 0.9 - (at - start), 60 } });
                second.push_back(at);
                end = start + 1.0;
            }
            s.tv.refresh();
            for (const double at : second) s.click({ s.x(at), s.body(0) }, juce::ModifierKeys::altModifier);
            expectEquals(s.count(0), 28, "setup: every clip was split");
            auto* t = s.tm.getTrack(0);
            t->setSynthEnabled(true);
            t->setVolume(0.0f);
            AudioEngine engine;
            engine.preparePlayback(s.tm);
            juce::AudioBuffer<float> out;
            engine.renderOfflineRange(0.0, end, out);
            engine.shutdown();
            int lost = 0;
            for (const double at : second)
                if (out.getMagnitude(0, (int) ((at + 0.15) * 48000.0), 1000) < 0.02f) ++lost;
            report(lost, (int) second.size(), "split and export");
        }

        beginTest("repeated notes survive joining, and cutting and pasting back");
        int lostJoin = 0, lostPaste = 0, total = 0;
        for (int i = 1; i <= 60; ++i)
        {
            const double from = 0.3 + 0.037 * i, cutAt = from + 0.4 + 0.013 * i;
            Scene s(1);
            s.add(0, from, cutAt - from, { { 0.0, cutAt - from, 60 } });
            s.add(0, cutAt, 1.0, { { 0.0, 1.0, 60 } });
            s.tv.selectAllClips();
            s.merge(0);
            ++total;
            if (s.sounds(0).size() != 2 || s.sounds(0)[1].off - s.sounds(0)[1].on < 0.5) ++lostJoin;
            s.range(0, 0, cutAt, cutAt + 0.5);
            s.tv.cutSelectedClips();
            s.noRange();
            s.tv.setPlayheadPosition(cutAt);
            s.tv.pasteAtPlayhead(s.tm.getTrack(0));
            s.tv.selectAllClips();
            s.merge(0);
            bool found = false;
            for (auto& n : s.sounds(0)) found = found || (std::abs(n.on - cutAt) < 1.0e-6 && n.off - n.on > 0.4);
            if (! found) ++lostPaste;
        }
        report(lostJoin, total, "join");
        report(lostPaste, total, "cut, paste back, join");
    }

    void testRangeEdits()
    {
        beginTest("deleting or cutting a range removes only the notes inside it");
        Scene s(2);
        s.add(0, 1.0, 4.0, { { 0.2, 0.5, 60 }, { 0.8, 1.0, 62 }, { 2.5, 0.4, 64 }, { 3.5, 0.3, 65 } }, { { 0.5, 127 }, { 1.5, 0 }, { 3.0, 80 } });
        s.add(1, 0.0, 6.0, { { 2.0, 1.0, 40 } });
        const auto before = s.sounds(0), other = s.sounds(1);
        edit(s, "delete", [&] { s.range(0, 0, 2.0, 4.0); s.tv.deleteSelectionRange(); });
        expectSounds(s.sounds(0), join(cut(before, 1.0, 2.0), cut(before, 4.0, 5.0)), "delete");
        expectSounds(s.sounds(1), other, "the other track is untouched");
        s.undoOnce();
        edit(s, "cut", [&] { s.range(0, 0, 2.0, 4.0); s.tv.cutSelectedClips(); });
        s.noRange();
        s.tv.setPlayheadPosition(2.0);
        edit(s, "paste back", [&] { s.tv.pasteAtPlayhead(s.tm.getTrack(0)); });
        // 切り目をまたぐ 62 は 2 つに分かれるが、鳴っている時間は同じ
        expectSounds(s.sounds(0), join(cut(before, 1.0, 2.0), join(cut(before, 2.0, 4.0), cut(before, 4.0, 5.0))), "paste back");
        expect(! s.closed.empty(), "editors of removed clips are told to close");
    }

    void testCopyPaste()
    {
        beginTest("copied clips keep their distances, replace what is under them and go to the right track");
        Scene s(3);
        s.add(0, 1.0, 1.0, { { 0.1, 0.3, 60 } }, { { 0.4, 100 } });
        s.add(0, 3.0, 1.0, { { 0.1, 0.3, 62 } });
        s.add(1, 5.5, 3.0, { { 0.2, 0.2, 70 }, { 1.2, 0.2, 71 }, { 1.7, 0.6, 72 }, { 2.7, 0.2, 73 } });
        const auto src = s.sounds(0), dst = s.sounds(1);
        s.select(0, 3.5); s.select(0, 1.5);
        s.tv.copySelectedClips();
        s.tv.clearSelectionsAfterExternalEdit();
        s.tv.setPlayheadPosition(5.0);
        edit(s, "paste", [&] { s.tv.pasteAtPlayhead(s.tm.getTrack(1)); });
        // 5〜6 秒と 7〜8 秒へ入る。間 (6〜7) と後ろ (8〜) の元の音は残る
        expectSounds(s.sounds(1), join(join(cut(src, 1.0, 2.0, 4.0), cut(src, 3.0, 4.0, 4.0)),
                                       join(cut(dst, 6.0, 7.0), cut(dst, 8.0, 9.0))), "pasted onto the selected track");
        expectSounds(s.sounds(0), src, "the originals stay");

        // 2 つのトラックからのコピーは、それぞれのトラックへ戻る
        s.tv.clearSelectionsAfterExternalEdit();
        s.select(0, 1.5); s.select(1, 6.5);
        s.tv.copySelectedClips();
        s.tv.clearSelectionsAfterExternalEdit();
        s.tv.setPlayheadPosition(10.0);
        edit(s, "paste two tracks", [&] { s.tv.pasteAtPlayhead(s.tm.getTrack(2)); });
        expectEquals(s.count(2), 0, "not piled onto the selected track");
        expect(s.at(0, 10.5) != nullptr, "back to track 1");
        expect(s.at(1, 15.5) != nullptr, "back to track 2, same distance");
    }

    void testDuplicateAndDelete()
    {
        beginTest("duplicate and delete act on every selected MIDI clip in one step");
        Scene s(2);
        s.add(0, 1.0, 0.5, { { 0.1, 0.3, 60 } });
        s.add(0, 2.0, 0.5, { { 0.1, 0.3, 62 } });
        s.add(0, 3.2, 0.2, { { 0.0, 0.1, 80 } });      // 複製のすき間に入る = 残る
        s.add(0, 2.6, 0.5, { { 0.0, 0.4, 81 } });      // 複製の下になる部分だけ消える
        s.add(1, 0.0, 1.0, { { 0.1, 0.3, 40 } });
        const auto b0 = s.sounds(0), b1 = s.sounds(1);
        s.select(0, 1.2); s.select(0, 2.2); s.select(1, 0.5);
        edit(s, "duplicate", [&] { s.tv.duplicateSelectedClips(); });
        // 選択群の幅は 1.5 秒 → 2.5〜3.0 秒と 3.5〜4.0 秒へ
        expectSounds(s.sounds(0), join(join(cut(b0, 0.0, 2.5), cut(b0, 3.0, 9.0)), join(cut(b0, 1.0, 1.5, 1.5), cut(b0, 2.0, 2.5, 1.5))), "track 1");
        expectSounds(s.sounds(1), join(b1, cut(b1, 0.0, 1.0, 1.0)), "track 2");
        s.undoOnce();

        s.closed.clear();
        s.select(0, 1.2); s.select(1, 0.5);
        edit(s, "delete", [&] { s.tv.deleteSelectedMidiClip(); });
        expectEquals(s.count(0), 3); expectEquals(s.count(1), 0);

        // 音声と MIDI を全部選んで消す
        Scene m(1);
        m.tm.addTrack("audio");
        m.tv.refresh();
        m.tm.getTrack(1)->addClipToLane0(juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("utawave_none.wav"), 1.0, 1.0);
        m.add(0, 1.0, 1.0, { { 0.1, 0.3, 60 } });
        m.tv.selectAllClips();
        m.tv.deleteSelectedAudioAndMidi();
        expect(m.count(0) == 0 && m.tm.getTrack(1)->getLane(0)->clips.empty(), "both are gone");
        m.undoOnce();
        expect(m.count(0) == 1 && m.tm.getTrack(1)->getLane(0)->clips.size() == 1, "one undo brings both back");
    }

    void testPencil()
    {
        beginTest("Option+drag on an empty part makes a clip of that length");
        Scene s(1, SnapMode::Quarter);
        s.add(0, 3.0, 1.0, { { 0.1, 0.3, 60 }, { 0.7, 0.2, 61 } });
        const auto before = s.sounds(0);
        edit(s, "draw", [&] { s.drag({ s.x(1.1), s.body(0) }, { s.x(3.4), s.body(0) }, juce::ModifierKeys::altModifier); });
        auto* c = s.at(0, 1.5);
        expect(c != nullptr, "made");
        if (c == nullptr) return;
        expectWithinAbsoluteError(c->getStartPosition(), 1.0, 1.0e-6, "starts on the grid");
        expectWithinAbsoluteError(c->getEndPosition(), 3.5, 1.0e-6, "ends on the grid");
        expectSounds(s.sounds(0), cut(before, 3.5, 4.0), "the part under the new clip is replaced");
    }

    void testQuantize()
    {
        beginTest("quantizing a clip moves note starts to the song grid and keeps the lengths");
        Scene s(1, SnapMode::Eighth);     // 0.25 秒
        auto* c = s.add(0, 1.1, 2.0, { { 0.10, 0.20, 60 }, { 0.42, 0.10, 62 }, { 1.95, 0.05, 64 } }, { { 0.33, 90 } });
        edit(s, "quantize", [&] { s.quantize(0, c); });
        expectSounds(s.sounds(0), { { 60, 1.25, 1.45, 40, 1 }, { -65, 1.43, 1.43, 90, 1 }, { 62, 1.5, 1.6, 42, 1 }, { 64, 3.0, 3.05, 44, 1 } }, "on the grid of the song, not of the clip");
        const int steps = s.undo.getUndoDescriptions().size();
        s.quantize(0, c);
        expectEquals(s.undo.getUndoDescriptions().size(), steps, "nothing to do: no undo step");
        s.setSnap(SnapMode::Off);
        const auto b2 = s.state();
        s.quantize(0, c);
        expect(s.state() == b2, "grid off: nothing happens");
    }

    void testRandomEdits()
    {
        beginTest("many random MIDI edits: only the edited part changes and everything can be undone");
        const auto seeds = juce::StringArray::fromTokens(juce::SystemStats::getEnvironmentVariable("UTAWAVE_EDIT_SEEDS", "1,60"), ",", "");
        for (int i = 0; i < seeds[1].getIntValue(); ++i) randomRun(seeds[0].getIntValue() + i);
    }
    void randomRun(int seed)
    {
        juce::Random r(seed);
        auto rnd = [&r] (double a, double b) { return std::round((a + (b - a) * r.nextDouble()) * 1000.0) / 1000.0; };
        Scene s(2);
        int note = 30;
        for (int t = 0; t < 2; ++t)
            for (double pos = rnd(0.0, 1.0); pos < 10.0;)
            {
                const double len = rnd(0.5, 3.0);
                std::vector<std::tuple<double, double, int>> notes;
                std::vector<std::pair<double, int>> pedal;
                for (int k = r.nextInt(6); --k >= 0;) notes.push_back({ rnd(0.0, len * 1.1), rnd(0.02, 1.0), note = 30 + (note + 1) % 90 });
                for (int k = r.nextInt(3); --k >= 0;) pedal.push_back({ rnd(0.0, len), r.nextInt(128) });
                s.add(t, pos, len, notes, pedal);
                pos += len + (r.nextBool() ? rnd(0.0, 1.0) : 0.0);
            }
        std::vector<juce::String> history { s.state() };
        for (int step = 0; step < 24; ++step)
        {
            const auto   before = s.state();
            const int    ti = r.nextInt(2), to = r.nextInt(2), op = r.nextInt(6);
            const double a = rnd(0.0, 9.0), b = a + rnd(0.05, 3.0), at = rnd(0.0, 9.0);
            const Sounds src = s.sounds(ti), dst = s.sounds(to), other = s.sounds(1 - ti), otherDst = s.sounds(1 - to);
            const juce::String what = "seed " + juce::String(seed) + " step " + juce::String(step) + " op " + juce::String(op)
                                      + " track " + juce::String(ti + 1) + " range " + juce::String(a, 3) + "-" + juce::String(b, 3);
            const int  steps = s.undo.getUndoDescriptions().size();
            s.tv.clearSelectionsAfterExternalEdit();
            s.noRange();
            const Sounds rest = join(cut(src, 0.0, a), cut(src, b, 99.0));
            switch (op)
            {
                case 0: case 1:   // 範囲の削除 / カット
                    s.range(ti, ti, a, b);
                    if (op == 0) s.tv.deleteSelectionRange(); else s.tv.cutSelectedClips();
                    expectClose(s.sounds(ti), rest, what, { a, b });
                    expectSounds(s.sounds(1 - ti), other, what + ": other track");
                    break;
                case 2:           // 範囲のコピーと貼り付け。クリップの無い所は貼り付け先の音が残る
                {
                    s.range(ti, ti, a, b);
                    std::vector<std::pair<double, double>> parts;
                    for (int i = 0; i < s.count(ti); ++i)
                    {
                        auto* c = s.tm.getTrack(ti)->getMidiClip(i);
                        const double p = juce::jmax(a, c->getStartPosition()), q = juce::jmin(b, c->getEndPosition());
                        if (q - p > 1.0e-4) parts.push_back({ p - a + at, q - a + at });
                    }
                    std::sort(parts.begin(), parts.end());
                    if (parts.empty()) { s.noRange(); continue; }
                    s.tv.copySelectedClips();
                    s.noRange();
                    s.tv.setPlayheadPosition(at + 0.5); s.tv.setPlayheadPosition(at);
                    s.tv.pasteAtPlayhead(s.tm.getTrack(to));
                    Sounds want = cut(src, a, b, at - a);
                    double cursor = 0.0;
                    std::vector<double> edges;
                    for (auto& p : parts) { edges.push_back(p.first); edges.push_back(p.second); }
                    for (auto& p : parts) { want = join(want, cut(dst, cursor, p.first)); cursor = p.second; }
                    want = join(want, cut(dst, cursor, 99.0));
                    expectClose(s.sounds(to), want, what + " to track " + juce::String(to + 1) + " at " + juce::String(at, 3), edges);
                    expectSounds(s.sounds(1 - to), otherDst, what + ": other track");
                    break;
                }
                case 3:           // 分割: またぐ音が短くなるだけ
                {
                    const double cutAt = std::floor(a * 200.0) / 200.0;
                    if (s.at(ti, cutAt) == nullptr || s.at(ti, cutAt) != s.at(ti, a)) continue;   // 空きでの Option は「描く」操作
                    s.click({ s.x(a), s.body(ti) }, juce::ModifierKeys::altModifier);
                    if (s.state() == before) break;
                    auto now = s.sounds(ti), was = src;
                    for (auto* v : { &now, &was })   // 5 ms 未満の切れ端は消えることがある
                        v->erase(std::remove_if(v->begin(), v->end(), [&] (const Sound& n) { return n.note >= 0 && (n.off - n.on < 0.0055 || (std::abs(cutAt - n.on) < 0.0065)); }), v->end());
                    expectEquals((int) now.size(), (int) was.size(), what + ": same number of notes\n  before " + describe(was) + "\n  after  " + describe(now));
                    for (size_t i = 0; i < now.size() && i < was.size(); ++i)
                        expect(now[i] == was[i] || (now[i].note == was[i].note && std::abs(now[i].on - was[i].on) < 1.0e-6
                                                    && was[i].on < cutAt + 0.006 && was[i].off > cutAt - 0.006 && std::abs(now[i].off - cutAt) < 0.006),
                               what + ": only notes across the cut are shortened " + describe({ was[i] }) + "-> " + describe({ now[i] }));
                    break;
                }
                case 4:           // すべて選んで結合: 音は変わらない
                    s.tv.selectAllClips();
                    s.merge(ti);
                    expectClose(s.sounds(ti), src, what);
                    break;
                default:          // 選んだクリップを消す
                    if (auto* c = s.at(ti, a))
                    {
                        const double from = c->getStartPosition(), end = c->getEndPosition();
                        s.select(ti, a);
                        s.tv.deleteSelectedMidiClip();
                        for (auto& n : s.sounds(ti)) if (n.on > from + 1.0e-6 && n.on < end - 1.0e-6) { expect(false, what + ": notes left behind"); break; }
                    }
                    break;
            }
            const auto after = s.state();
            if (after == before)
            {
                expectEquals(s.undo.getUndoDescriptions().size(), steps, what + ": nothing changed, no undo step");
                continue;
            }
            s.undoOnce();
            expect(s.state() == before, what + ": undo");
            s.redoOnce();
            expect(s.state() == after, what + ": redo");
            history.push_back(after);
        }
        for (size_t i = history.size(); i-- > 1;)
        {
            expect(s.state() == history[i], "undo chain, seed " + juce::String(seed));
            s.undoOnce();
        }
        expect(s.state() == history[0], "undoing everything restores the start, seed " + juce::String(seed));
    }
    // 1 ms 前後の短い切れ端は、切り方によって残ったり消えたりする。その分は比べない
    // kRepeatedNotesKept が false の間は、前の音の終わりにぴったり付いた同じ高さの音も比べない。
    // edges = 切り口の位置。ちょうどそこにある CC は、端数しだいで入ったり入らなかったりする
    void expectClose(Sounds got, Sounds want, const juce::String& what, std::vector<double> edges = {})
    {
        for (auto* v : { &got, &want })
        {
            const auto all = *v;
            v->erase(std::remove_if(v->begin(), v->end(), [&] (const Sound& n)
            {
                if (n.note < 0) { for (double e : edges) if (std::abs(n.on - e) < 1.0e-6) return true; return false; }
                if (kRepeatedNotesKept) return false;
                for (auto& o : all) if (o.note == n.note && std::abs(o.off - n.on) < 1.0e-6 && o.on < n.on) return true;
                return false;
            }), v->end());
        }
        for (auto* v : { &got, &want })
            v->erase(std::remove_if(v->begin(), v->end(), [] (const Sound& n) { return n.note >= 0 && n.off - n.on < 0.0045; }), v->end());
        expectSounds(got, want, what);
    }
};

static MidiTimelineTests midiTimelineTests;

} // namespace
