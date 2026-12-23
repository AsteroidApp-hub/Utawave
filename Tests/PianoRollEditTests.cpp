// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — ピアノロールのノート編集のユニットテスト (決まった乱数で操作を続ける)
//
// 本物の PianoRollEditor をキー操作とマウス操作で動かし、1 操作ごとに次を確かめる:
//   ・操作した音だけが変わり、ほかの音・CC・隠れた音は 1 つも変わらない
//   ・元に戻す 1 回で編集前と、やり直しで編集後と同じになる (アプリと同じ共有の UndoManager)
//   ・音がクリップの外へ出たり、長さが無くなったりしない
// expect は ASCII。

#include <JuceHeader.h>
#include "../Source/UI/PianoRollEditor.h"
#include "../Source/Tracks/MidiClip.h"

// 画面上の位置を知るための窓口 (本体側にテスト用の口を足さない)。明示的インスタンス化ではアクセス指定が検査されない
namespace pianoRollPeek
{
    template <typename Tag, typename Tag::type Member>
    struct Expose { friend typename Tag::type access(Tag) { return Member; } };
    struct PitchToY { using type = int (PianoRollEditor::*)(int) const;    friend type access(PitchToY); };
    struct TimeToX  { using type = int (PianoRollEditor::*)(double) const; friend type access(TimeToX); };
    struct YToPitch { using type = int (PianoRollEditor::*)(int) const;    friend type access(YToPitch); };
    template struct Expose<PitchToY, &PianoRollEditor::pitchToY>;
    template struct Expose<TimeToX,  &PianoRollEditor::timeToX>;
    template struct Expose<YToPitch, &PianoRollEditor::yToPitch>;
}

namespace
{

struct RollNote
{
    int pitch; double on, off; int vel;
    bool operator== (const RollNote& o) const
    { return pitch == o.pitch && vel == o.vel && std::abs(on - o.on) < 1.0e-7 && std::abs(off - o.off) < 1.0e-7; }
    bool operator< (const RollNote& o) const
    { return std::abs(on - o.on) > 1.0e-7 ? on < o.on : pitch < o.pitch; }
    double len() const { return off - on; }
};
using RollNotes = std::vector<RollNote>;

class PianoRollEditTests : public juce::UnitTest
{
public:
    PianoRollEditTests() : juce::UnitTest("PianoRoll note edits") {}

    static constexpr int kShift = juce::ModifierKeys::shiftModifier, kCmd = juce::ModifierKeys::commandModifier, kAlt = juce::ModifierKeys::altModifier;

    struct Scene
    {
        MidiClip          clip { 4.0, 6.0 };
        juce::UndoManager um;
        std::unique_ptr<PianoRollEditor> ed;

        Scene()
        {
            ed = std::make_unique<PianoRollEditor>(clip, 120.0);
            ed->setSize(1400, 560);
            ed->setUndoManager(&um);
            juce::Component::SafePointer<PianoRollEditor> safe(ed.get());
            ed->setExternalReloadCallback([safe] (MidiClip*) { if (auto* p = safe.getComponent()) p->reloadNotesFromClip(); });
        }
        void put(int pitch, double on, double off, int vel)
        {
            clip.getSequence().addEvent(juce::MidiMessage::noteOn (1, pitch, (juce::uint8) vel), on);
            clip.getSequence().addEvent(juce::MidiMessage::noteOff(1, pitch), off);
        }
        void loaded() { clip.getSequence().updateMatchedPairs(); ed->reloadNotesFromClip(); }
        RollNotes notes() const
        {
            RollNotes out;
            juce::MidiMessageSequence seq(clip.getSequence());
            seq.updateMatchedPairs();
            for (int i = 0; i < seq.getNumEvents(); ++i)
            {
                auto* e = seq.getEventPointer(i);
                if (e->message.isNoteOn())
                    out.push_back({ e->message.getNoteNumber(), e->message.getTimeStamp(),
                                    e->noteOffObject != nullptr ? e->noteOffObject->message.getTimeStamp() : -1.0, e->message.getVelocity() });
            }
            std::sort(out.begin(), out.end());
            return out;
        }
        // 音以外のイベント + クリップの長さ
        juce::String rest() const
        {
            juce::StringArray a;
            for (auto* e : clip.getSequence())
                if (! e->message.isNoteOnOrOff())
                    a.add(juce::String(e->message.getTimeStamp(), 6) + ":" + juce::String::toHexString(e->message.getRawData(), e->message.getRawDataSize()));
            a.sort(false);
            return a.joinIntoString(" ");
        }
        void settle()   // 編集の確定 (次のメッセージで積まれる) を待つ
        {
            bool done = false;
            juce::MessageManager::callAsync([&done] { done = true; });
            for (int i = 0; i < 200 && ! done; ++i) juce::MessageManager::getInstance()->runDispatchLoopUntil(1);
        }
        int   y(int pitch)  const { return (ed.get()->*access(pianoRollPeek::PitchToY{}))(pitch) + 6; }
        int   x(double sec) const { return (ed.get()->*access(pianoRollPeek::TimeToX{}))(sec); }
        int   pitchAt(int yy) const { return (ed.get()->*access(pianoRollPeek::YToPitch{}))(yy); }
        juce::MouseEvent ev(juce::Point<int> p, int mods)
        {
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), p.toFloat(), juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier | mods),
                                    0.0f, 0.0f, 0.0f, 0.0f, 0.0f, ed.get(), ed.get(), juce::Time::getCurrentTime(), p.toFloat(), juce::Time::getCurrentTime(), 1, false);
        }
        void click(juce::Point<int> p, int mods = 0) { juce::Component& c = *ed; c.mouseDown(ev(p, mods)); c.mouseUp(ev(p, mods)); }
        void drag(juce::Point<int> a, juce::Point<int> b, int mods = 0)
        { juce::Component& c = *ed; c.mouseDown(ev(a, mods)); c.mouseDrag(ev(b, mods)); c.mouseUp(ev(b, mods)); }
        juce::Point<int> middle(const RollNote& n) const { return { x((n.on + n.off) * 0.5), y(n.pitch) }; }
        void key(int code, int mods = 0) { ed->keyPressed(juce::KeyPress(code, juce::ModifierKeys(mods), 0)); }
        void unselect() { click({ x(5.95), 60 + 26 }); }
    };

    static juce::String describe(const RollNotes& v)
    {
        juce::String s;
        for (auto& n : v) s << "{" << n.pitch << " " << juce::String(n.on, 4) << "-" << juce::String(n.off, 4) << " v" << n.vel << "} ";
        return s;
    }
    static RollNotes without(RollNotes v, const std::set<int>& pitches)
    {
        v.erase(std::remove_if(v.begin(), v.end(), [&] (const RollNote& n) { return pitches.count(n.pitch) > 0; }), v.end());
        return v;
    }
    static RollNotes only(RollNotes v, const std::set<int>& pitches)
    {
        v.erase(std::remove_if(v.begin(), v.end(), [&] (const RollNote& n) { return pitches.count(n.pitch) == 0; }), v.end());
        return v;
    }

    void runTest() override
    {
        testEdges();
        testSongTiming();
        beginTest("random note edits: only the chosen notes change, and every step can be undone");
        const auto seeds = juce::StringArray::fromTokens(juce::SystemStats::getEnvironmentVariable("UTAWAVE_EDIT_SEEDS", "1,40"), ",", "");
        for (int i = 0; i < seeds[1].getIntValue(); ++i) randomRun(seeds[0].getIntValue() + i);
        for (int op = 0; op < kOps; ++op) expect(counts[op] > 0 || seeds[1].getIntValue() < 40, "operation " + juce::String(op) + " was tried");
    }

    // 途中でテンポ/拍子が変わる曲・4/4 でない曲でも、タイムラインと同じ拍に合う
    // (以前は「曲頭のテンポのまま・4/4・クリップ先頭が拍の頭」として数えていた)
    void testSongTiming()
    {
        beginTest("quantize, duplicate, pen and step input follow the song's tempo and meter");
        juce::Random r(20261223);
        for (int song = 0; song < 40; ++song)
        {
            const juce::String at = "song " + juce::String(song) + " ";
            Scene s;
            AppSettings t;
            t.initialBpm     = 60.0 + r.nextInt(12000) / 100.0;
            t.meterNumerator = 2 + r.nextInt(6);
            t.bpmChanges     = { { 5.0 + r.nextDouble() * 4.0, 60.0 + r.nextInt(12000) / 100.0 } };
            t.meterChanges   = { { 2, 2 + r.nextInt(6), 4 } };
            s.clip.setStartPosition(r.nextDouble() * 4.0);
            s.ed->setTiming(t);
            s.ed->setSnapMode(SnapMode::Eighth);
            const double clipAt = s.clip.getStartPosition();
            auto offBeat = [&](double sec) { const double h = t.beatsAtTime(clipAt + sec) * 2.0; return std::abs(h - std::round(h)); };
            for (int i = 0; i < 6; ++i) s.put(60 + i, 0.5 + i * 0.8, 0.9 + i * 0.8, 80);
            s.loaded();

            s.key('Q');
            s.settle();
            auto n = s.notes();
            expectEquals((int) n.size(), 6, at + "notes stay");
            for (auto& x : n) expect(offBeat(x.on) < 1.0e-5, at + "quantized to the beat " + describe({ x }));

            s.ed->quantizeNoteEnds();
            s.settle();
            for (auto& x : s.notes()) expect(offBeat(x.off) < 1.0e-5 && x.len() > 0.02, at + "ends on the beat " + describe({ x }));

            s.key('A', kCmd);
            s.key('D', kCmd);
            s.settle();
            n = s.notes();
            expectEquals((int) n.size(), 12, at + "duplicated");
            for (auto& x : n) expect(offBeat(x.on) < 1.0e-5 && offBeat(x.off) < 1.0e-5, at + "copies on the beat " + describe({ x }));
            int bar = 0, beat = 0;
            t.barAndBeatAtTime(clipAt + s.clip.getDuration(), bar, beat);
            expect(beat == 1 && offBeat(s.clip.getDuration()) < 1.0e-5, at + "the clip grows to a bar line");

            // ステップ入力: 1 音ごとに 1 拍進み、戻ると同じ所に戻る
            s.ed->setPlayheadPosition(1.0);
            s.ed->setMidiInputAvailable(true);
            s.ed->setStepModeForTests(true);
            const double from = s.ed->getStepPosForTests();
            for (int i = 0; i < 4; ++i) s.key(juce::KeyPress::rightKey);
            const double to = s.ed->getStepPosForTests();
            const double moved = t.beatsAtTime(clipAt + to) - t.beatsAtTime(clipAt + from);
            expectWithinAbsoluteError(moved, 2.0, 1.0e-5, at + "four eighths are two beats");
            for (int i = 0; i < 4; ++i) s.key(juce::KeyPress::leftKey);
            expectWithinAbsoluteError(s.ed->getStepPosForTests(), from, 1.0e-6, at + "and back");
        }
    }

    void testEdges()
    {
        beginTest("a group stops at the edges without losing its shape");
        Scene s;
        s.put(60, 0.004, 0.5, 80);
        s.put(64, 1.0, 5.996, 81);
        s.put(120, 2.0, 2.5, 82);
        s.loaded();
        auto notes = [&s] { return describe(s.notes()); };
        s.key('A', kCmd);
        s.key(juce::KeyPress::leftKey);
        s.settle();
        expectEquals(notes(), juce::String("{60 0.0000-0.4960 v80} {64 0.9960-5.9920 v81} {120 1.9960-2.4960 v82} "), "left: stops at the clip start");
        for (int i = 0; i < 3; ++i) { s.key(juce::KeyPress::rightKey); s.settle(); }
        expectEquals(notes(), juce::String("{60 0.0080-0.5040 v80} {64 1.0040-6.0000 v81} {120 2.0040-2.5040 v82} "), "right: stops at the clip end");
        const auto before = notes();
        s.key(juce::KeyPress::upKey, kShift);
        s.settle();
        expectEquals(notes(), before, "an octave that does not fit does not move at all");
        s.key(juce::KeyPress::downKey, kShift);
        s.settle();
        expectEquals(notes(), juce::String("{48 0.0080-0.5040 v80} {52 1.0040-6.0000 v81} {108 2.0040-2.5040 v82} "), "octave down");
        while (s.um.canUndo()) s.um.undo();
        s.settle();
        expectEquals(notes(), juce::String("{60 0.0040-0.5000 v80} {64 1.0000-5.9960 v81} {120 2.0000-2.5000 v82} "), "all undone");
    }

    static constexpr int kOps = 12;
    int counts[kOps] {};

    void randomRun(int seed)
    {
        juce::Random r(seed);
        auto rnd = [&r] (double a, double b) { return std::round((a + (b - a) * r.nextDouble()) * 1000.0) / 1000.0; };
        Scene s;
        const int low = s.pitchAt(440), high = s.pitchAt(100);   // 画面に見えている音の高さ
        std::vector<int> pitches;
        for (int p = low; p <= high; p += 2) pitches.push_back(p);
        for (size_t i = pitches.size(); i-- > 1;) std::swap(pitches[i], pitches[(size_t) r.nextInt((int) i + 1)]);
        for (int i = 0; i < 7; ++i) { const double on = rnd(0.0, 5.0); s.put(pitches[(size_t) i], on, juce::jmin(6.0, on + rnd(0.05, 1.2)), 40 + i); }
        const RollNote hidden { 20, 7.0, 7.5, 33 };              // 右端を縮めて隠れた音
        s.put(hidden.pitch, hidden.on, hidden.off, hidden.vel);
        s.clip.getSequence().addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), rnd(0.0, 5.0));
        s.clip.getSequence().addEvent(juce::MidiMessage::pitchWheel(1, 9000), rnd(0.0, 5.0));
        s.loaded();
        const auto rest = s.rest();
        const SnapMode grids[] { SnapMode::Off, SnapMode::Quarter, SnapMode::Eighth, SnapMode::Sixteenth };

        for (int step = 0; step < 20; ++step)
        {
            const auto grid = grids[r.nextInt(4)];
            const double u  = snapModeUnitSecs(grid, 120.0);
            s.ed->setSnapMode(grid);
            s.unselect();
            s.settle();
            const auto   before = s.notes();
            const double durBefore = s.clip.getDuration();
            const int    op = r.nextInt(kOps);
            RollNotes visible = without(before, { hidden.pitch });
            if (visible.empty()) return;
            // 1〜3 個を選ぶ (高さが見えていて、同じ高さの音がほかに無いもの)
            RollNotes chosen;
            for (int i = 0; i < 1 + r.nextInt(3); ++i)
            {
                const auto& n = visible[(size_t) r.nextInt((int) visible.size())];
                if (n.pitch <= low || n.pitch >= high || n.len() < 0.04 || n.on > 5.9 || only(visible, { n.pitch }).size() != 1) continue;
                if (std::find(chosen.begin(), chosen.end(), n) != chosen.end()) continue;
                chosen.push_back(n);
            }
            if (chosen.empty()) continue;
            std::sort(chosen.begin(), chosen.end());
            const juce::String what = "seed " + juce::String(seed) + " step " + juce::String(step) + " op " + juce::String(op) + " grid " + juce::String(u, 3)
                                      + " chosen " + describe(chosen);
            for (size_t i = 0; i < chosen.size(); ++i) s.click(s.middle(chosen[i]), i > 0 ? kShift : 0);
            s.settle();
            expect(s.notes() == before, what + ": selecting changes nothing");
            expectEquals(s.ed->getSelectedCountForTests(), (int) chosen.size(), what + ": selected");
            std::set<int> touched;
            for (auto& n : chosen) touched.insert(n.pitch);
            const int steps = s.um.getUndoDescriptions().size();
            RollNotes want = chosen;      // 選んだ音がどうなるはずか
            bool exact = true;
            double span = 0.0;
            {
                double a = 99.0, b = 0.0;
                for (auto& n : chosen) { a = juce::jmin(a, n.on); b = juce::jmax(b, n.off); }
                span = b - a;
                if (u > 0.0) span = std::ceil(span / u - 1.0e-9) * u;
            }
            ++counts[op];
            switch (op)
            {
                case 0: s.key(juce::KeyPress::deleteKey); want.clear(); break;
                case 1:                                                    // 半音 / オクターブ
                {
                    const int d = r.nextBool() ? 1 : -1;
                    if (only(visible, touched).size() != chosen.size()) continue;
                    s.key(d > 0 ? juce::KeyPress::upKey : juce::KeyPress::downKey);
                    for (auto& n : want) { n.pitch += d; touched.insert(n.pitch); }
                    if (! only(visible, touched).empty() && only(visible, touched).size() != chosen.size()) exact = false;   // 同じ高さに並んだ
                    break;
                }
                case 2:                                                    // 左右に 10 ms
                {
                    const double d = r.nextBool() ? 0.01 : -0.01;
                    s.key(d > 0.0 ? juce::KeyPress::rightKey : juce::KeyPress::leftKey);
                    double move = d;
                    for (auto& n : chosen) move = d < 0.0 ? juce::jmax(move, -n.on) : juce::jmin(move, durBefore - n.off);
                    for (auto& n : want) { n.on += move; n.off += move; }
                    break;
                }
                case 3:                                                    // 複製
                    s.key('D', kCmd);
                    for (auto n : chosen) { n.on += span; n.off += span; want.push_back(n); }
                    break;
                case 4:                                                    // クォンタイズ
                    s.key('Q');
                    if (u > 0.0)
                        for (auto& n : want)
                        {
                            const double on = juce::jmin(std::round(n.on / u) * u, durBefore - 0.01), len = juce::jmin(n.len(), durBefore - on);
                            if (std::abs(on - n.on) > 1.0e-9) { n.on = on; n.off = on + juce::jmax(0.01, len); }
                        }
                    break;
                case 5:                                                    // 終わりをグリッドへ
                    s.ed->quantizeNoteEnds();
                    if (u > 0.0)
                        for (auto& n : want)
                        {
                            double end = std::round(n.off / u) * u;
                            if (end <= n.on + 1.0e-9) end = (std::floor(n.on / u + 1.0e-9) + 1.0) * u;
                            n.off = juce::jmax(n.on + 0.01, juce::jmin(end, durBefore));
                        }
                    break;
                case 6:                                                    // レガート
                    s.key('L');
                    for (auto& n : want)
                    {
                        double next = 99.0;
                        for (auto& o : visible) if (o.on > n.on + 1.0e-6) next = juce::jmin(next, o.on);
                        if (next < 99.0) n.off = juce::jmax(n.off, next);
                    }
                    break;
                case 7:                                                    // Option+クリックで分割
                {
                    const auto n = chosen.back();
                    s.click(s.middle(n), kAlt);
                    touched = { n.pitch };
                    want.clear();
                    const auto now = only(s.notes(), touched);
                    if (n.len() > 0.05)
                    {
                        expectEquals((int) now.size(), 2, what + ": split in two");
                        if (now.size() == 2)
                            expect(std::abs(now[0].on - n.on) < 1.0e-7 && std::abs(now[0].off - now[1].on) < 1.0e-7 && std::abs(now[1].off - n.off) < 1.0e-7
                                   && std::abs(now[1].on - (n.on + n.off) * 0.5) < 0.006, what + ": halves " + describe(now));
                    }
                    exact = false;
                    break;
                }
                case 8:                                                    // つかんで横へ動かす (縦はそのまま)
                {
                    const auto a = s.middle(chosen[0]);
                    const int  dx = r.nextInt(300) - 150;
                    s.drag(a, a.translated(dx, 0));
                    const auto now = only(s.notes(), touched);
                    exact = false;
                    expectEquals((int) now.size(), (int) chosen.size(), what + ": same number of notes");
                    for (size_t i = 0; i < now.size() && i < chosen.size(); ++i)
                    {
                        const auto was = only(chosen, { now[i].pitch })[0];
                        expectWithinAbsoluteError(now[i].len(), was.len(), 1.0e-6, what + ": lengths stay");
                        expectWithinAbsoluteError(now[i].on - was.on, now[0].on - only(chosen, { now[0].pitch })[0].on, 1.0e-6, what + ": all move by the same amount");
                    }
                    break;
                }
                case 9: s.ed->equalizeLengths();                           // 長さを揃える (最も早い音の長さに。同時に始まる音はどちらが基準でもよい)
                    if (chosen.size() > 1 && std::abs(chosen[0].on - chosen[1].on) < 1.0e-7) exact = false;
                    for (auto& n : want) if (chosen.size() > 1) n.off = n.on + juce::jmax(0.01, juce::jmin(chosen[0].len(), durBefore - n.on));
                    break;
                case 10: s.ed->resolveOverlaps(); break;                   // 高さが違う音どうしは変わらない
                default:                                                   // カットして貼り付け
                {
                    const double at = rnd(0.0, 3.0);
                    s.key('X', kCmd);
                    s.settle();
                    s.ed->setPlayheadPosition(at);
                    s.key('V', kCmd);
                    exact = false;
                    const auto now = only(s.notes(), touched);
                    expectEquals((int) now.size(), (int) chosen.size(), what + ": pasted " + describe(now));
                    for (size_t i = 0; i < now.size() && i < chosen.size(); ++i)
                        expect(now[i].pitch == chosen[i].pitch && std::abs((now[i].on - now[0].on) - (chosen[i].on - chosen[0].on)) < 1.0e-6
                               && now[i].vel == chosen[i].vel, what + ": same shape " + describe(now));
                    break;
                }
            }
            const bool grew = s.clip.getDuration() > durBefore;
            s.settle();
            const auto after = s.notes();
            std::sort(want.begin(), want.end());
            // クリップが自動で伸びた時、縮めて隠した音は捨てる (伸びた所で急に鳴り出さないように・決めた仕様)
            auto others = without(before, touched);
            if (grew) others = without(others, { hidden.pitch });
            expect(without(after, touched) == others, what + ": other notes changed\n  before " + describe(before) + "\n  after  " + describe(after));
            if (exact)
            {
                auto got = only(after, touched);
                expect(got == want, what + "\n  got  " + describe(got) + "\n  want " + describe(want));
            }
            expectEquals(s.rest(), rest, what + ": pedal and pitch bend stay");
            for (auto& n : after)
                if (n.pitch != hidden.pitch)
                    expect(n.on >= -1.0e-9 && n.len() >= 0.0099 && n.off <= s.clip.getDuration() + 1.0e-6, what + ": inside the clip " + describe({ n }));
            if (grew && op != 3 && op != 11) expect(false, what + ": the clip grew");
            if (grew) { s.um.undo(); s.settle(); if (op == 11) { s.um.undo(); s.settle(); } expect(s.notes() == before && std::abs(s.clip.getDuration() - durBefore) < 1.0e-9, what + ": undo with a longer clip"); continue; }
            const int pushed = s.um.getUndoDescriptions().size() - steps;
            if (after == before) { if (op != 11) expectEquals(pushed, 0, what + ": nothing changed, no undo step"); continue; }
            s.um.undo(); s.settle();
            if (op == 11) { s.um.undo(); s.settle(); }
            expect(s.notes() == before && s.rest() == rest, what + ": undo\n  got  " + describe(s.notes()) + "\n  want " + describe(before));
            s.um.redo(); s.settle();
            if (op == 11) { s.um.redo(); s.settle(); }
            expect(s.notes() == after, what + ": redo");
        }
    }
};

static PianoRollEditTests pianoRollEditTests;

} // namespace
