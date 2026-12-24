// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — ピアノロールの画面操作のユニットテスト (ノート編集の乱数テストは PianoRollEditTests)
//
// 本物の PianoRollEditor をマウス・キー・ホイールで動かし、表示の動き (スクロール / 拡大 / 追従)、
// 試聴の音の鳴らし始めと止め忘れ、下のレーンの操作、カーソルと数値の表示を確かめる。expect は ASCII。

#include <JuceHeader.h>
#include "PianoRollTestScene.h"

namespace
{

class PianoRollScreenTests : public juce::UnitTest
{
public:
    PianoRollScreenTests() : juce::UnitTest("PianoRoll screen") {}

    void runTest() override
    {
        testSelection();
        testDoubleClick();
        testPen();
        testEdges();
        testSplit();
        testVelocityBars();
        testVelocityFromNotes();
        testRamp();
        testLanePoints();
        testValueEntry();
        testAudition();
        testNotePreview();
        testRuler();
        testLaneHeight();
        testWheel();
        testFollow();
        testKeysAndBoxes();
        testHover();
        testPainting();
        testSamePlace();
        testCorner();
    }

private:
    struct Song : Scene   // 和音 (60 / 64 / 67) と、あとに続く 62 / 65
    {
        std::vector<std::pair<int, bool>> heard;   // 試聴で鳴らした / 止めた音
        Song()
        {
            put(60, 0.50, 1.00, 100); put(64, 0.50, 1.00, 80); put(67, 0.50, 1.00, 60);
            put(62, 1.50, 2.00, 70);  put(65, 2.50, 3.00, 90);
            loaded();
            ed->onPreviewNote = [this](int n, float, bool on) { heard.emplace_back(n, on); };
        }
        ~Song() { ed.reset(); }   // 鳴っている音を止める知らせが届くので、heard より先に消す
        RollNote note(int pitch, int nth = 0) const
        {
            for (auto& n : notes()) if (n.pitch == pitch && nth-- == 0) return n;
            return { -1, 0, 0, 0 };
        }
        int  selectedCount() const { return ::selectedCount(*ed); }
        int  laneTop() const    { return ed->getHeight() - ed->getScene().layout.laneHeight(); }
        int  laneMiddle() const { return laneTop() + ed->getScene().layout.laneHeight() / 2; }
        juce::Point<int> bar(int pitch) const { return { x(note(pitch).on) + 2, laneMiddle() }; }
        juce::Component& c() { return *ed; }
        void twice(juce::Point<int> p, int mods = 0) { click(p, mods); click(p, mods); c().mouseDoubleClick(ev(p, mods)); settle(); }
        void wheel(juce::Point<int> p, float dx, float dy, int mods = 0)
        {
            juce::MouseWheelDetails w; w.deltaX = dx; w.deltaY = dy; w.isReversed = false; w.isSmooth = true; w.isInertial = false;
            c().mouseWheelMove(ev(p, mods), w);
        }
        juce::MouseCursor hover(juce::Point<int> p, int mods = 0) { c().mouseMove(ev(p, mods)); return ed->getMouseCursor(); }
        juce::String readout() const { return ed->getScene().readout; }
        juce::Image picture() { juce::Image im(juce::Image::RGB, ed->getWidth(), ed->getHeight(), true); juce::Graphics g(im); ed->paintEntireComponent(g, true); return im; }
        int stillSounding() const
        {
            std::map<int, int> on;
            for (auto& [n, isOn] : heard) on[n] = isOn;
            int count = 0; for (auto& e : on) count += e.second;
            return count;
        }
    };
    static juce::Point<int> plus(juce::Point<int> p, int dx, int dy) { return { p.x + dx, p.y + dy }; }
    static int differentPixels(const juce::Image& a, const juce::Image& b)
    {
        int n = 0;
        for (int yy = 0; yy < a.getHeight(); ++yy) for (int xx = 0; xx < a.getWidth(); ++xx) n += a.getPixelAt(xx, yy) != b.getPixelAt(xx, yy);
        return n;
    }
    // 1 回の「元に戻す」で元どおり、「やり直し」でまた同じ
    void undoable(Song& s, const RollNotes& before, const juce::String& what)
    {
        s.settle();
        const auto after = s.notes();
        s.key('Z', kCmd);         expect(s.notes() == before, what + ": undo");
        s.key('Z', kCmd | kShift); expect(s.notes() == after, what + ": redo");
        s.key('Z', kCmd);
        s.um.clearUndoHistory();
    }

    void testSelection()
    {
        beginTest("choosing notes with clicks and a frame");
        Song s; s.ed->setSnapMode(SnapMode::Off);
        const auto before = s.notes();
        s.click(s.middle(s.note(60)));          expectEquals(s.selectedCount(), 1);
        s.click(s.middle(s.note(64)), kCmd);    expectEquals(s.selectedCount(), 2, "Cmd adds");
        s.click(s.middle(s.note(64)), kCmd);    expectEquals(s.selectedCount(), 1, "Cmd again removes");
        s.click(s.middle(s.note(67)), kShift);  expectEquals(s.selectedCount(), 2, "Shift adds");
        s.click(s.middle(s.note(67)), kShift);  expectEquals(s.selectedCount(), 2, "Shift again keeps");
        s.click(s.middle(s.note(62)));          expectEquals(s.selectedCount(), 1, "a plain click starts over");
        const juce::Point<int> from { s.x(0.3), s.y(69) }, to { s.x(1.2), s.y(58) };
        s.drag(from, to);                       expectEquals(s.selectedCount(), 3, "the frame takes the chord");
        s.drag({ s.x(2.3), s.y(69) }, { s.x(3.2), s.y(58) }, kShift); expectEquals(s.selectedCount(), 4, "Shift frame adds");
        s.drag(to, from);                       expectEquals(s.selectedCount(), 3, "drawn from the other corner");
        s.unselect();                           expectEquals(s.selectedCount(), 0);
        s.settle();
        expect(s.notes() == before, "choosing changes nothing");
        expect(! s.um.canUndo(), "and leaves nothing to undo");
    }

    void testDoubleClick()
    {
        beginTest("double-click adds and removes notes only on the grid");
        Song s; s.ed->setSnapMode(SnapMode::Quarter);
        const auto before = s.notes();
        s.twice({ s.x(4.05), s.y(70) });
        expectEquals((int) s.notes().size(), (int) before.size() + 1);
        expect(s.note(70) == RollNote { 70, 4.0, 4.5, 102 }, "one step long, on the grid");
        undoable(s, before, "add");
        s.twice(s.middle(s.note(62)));
        expect(s.note(62).pitch < 0 && s.notes().size() == before.size() - 1, "the note goes away");
        undoable(s, before, "remove");
        s.ed->setSnapMode(SnapMode::Off);
        s.twice({ s.x(4.05), s.y(70) });
        expectWithinAbsoluteError(s.note(70).on, 4.05, 0.006, "grid off: where it was clicked");
        undoable(s, before, "add without the grid");
        // 置く場所ではない所
        s.twice({ 20, s.y(70) });
        s.twice({ s.x(4.05), 10 });
        s.twice({ s.x(4.05), 36 });
        s.twice({ s.x(4.05), s.laneTop() });
        s.twice({ s.x(4.05), s.laneMiddle() });
        s.twice({ s.x(6.05), s.y(70) });
        expect(s.notes() == before, "keyboard, tool bar, ruler, border, lane and past the end add nothing");
        expect(! s.um.canUndo());
        // 横にスクロールして鍵盤の裏に音が隠れている時
        s.ed->getScene().layout.scrollX = 150;
        s.twice({ 20, s.y(60) });
        expect(s.notes() == before, "a note hidden behind the keyboard stays");
    }

    void testPen()
    {
        beginTest("pen: a click places a note and a drag sets its length and pitch");
        for (const bool cmd : { false, true })
        {
            Song s; s.ed->setSnapMode(SnapMode::Eighth);
            const auto before = s.notes();
            const int mods = cmd ? kCmd : 0;
            if (! cmd) { s.key('D'); expect(s.ed->getToolbar().pen.getToggleState(), "D turns the pen on"); }
            s.click({ s.x(4.02), s.y(70) }, mods);
            expect(s.note(70) == RollNote { 70, 4.0, 4.25, 102 }, "one step");
            undoable(s, before, "click");
            s.drag({ s.x(4.02), s.y(70) }, { s.x(4.98), s.y(72) }, mods);
            expect(s.note(72) == RollNote { 72, 4.0, 5.0, 102 }, "longer and higher");
            undoable(s, before, "drag");
            s.drag({ s.x(5.02), s.y(70) }, { s.x(9.0), s.y(70) }, mods);
            expect(s.note(70) == RollNote { 70, 5.0, 6.0, 102 }, "stops at the end of the clip");
            undoable(s, before, "past the end");
            s.drag({ s.x(4.02), s.y(70) }, { s.x(3.0), s.y(70) }, mods);
            expect(s.note(70) == RollNote { 70, 4.0, 4.25, 102 }, "never shorter than one step");
            undoable(s, before, "to the left");
            s.twice({ s.x(4.02), s.y(70) }, mods);
            expect(s.note(70).pitch == 70, "a quick second click does not remove the new note");
            expectEquals(s.stillSounding() <= 1 ? 1 : 0, 1, "one preview at a time");
        }
        Song s; s.key('D');
        s.drag({ s.x(0.3), s.y(69) }, { s.x(1.2), s.y(58) }, kShift);
        expectEquals(s.selectedCount(), 3, "Shift still draws a frame with the pen");
        s.key('D'); expect(! s.ed->getToolbar().pen.getToggleState(), "D again turns it off");
    }

    void testEdges()
    {
        beginTest("dragging the ends of notes");
        Song s; s.ed->setSnapMode(SnapMode::Eighth);
        const auto before = s.notes();
        const auto left  = [&](int p) { return juce::Point<int> { s.x(s.note(p).on) + 2,  s.y(p) }; };
        const auto right = [&](int p) { return juce::Point<int> { s.x(s.note(p).off) - 2, s.y(p) }; };
        s.drag(right(62), plus(right(62), 98, 0));
        expect(s.note(62) == RollNote { 62, 1.5, 2.5, 70 }, "right end, on the grid");
        undoable(s, before, "right end");
        s.drag(left(62), plus(left(62), -52, 0));
        expect(s.note(62) == RollNote { 62, 1.25, 2.0, 70 }, "left end, the other end stays");
        undoable(s, before, "left end");
        s.drag(left(62), plus(left(62), 400, 0));
        expect(s.note(62).off == 2.0 && s.note(62).len() > 0.0, "never turned inside out");
        undoable(s, before, "left end too far");
        s.drag(right(65), plus(right(65), 3000, 0));
        expectWithinAbsoluteError(s.note(65).off, 6.0, 1.0e-9, "stops at the end of the clip");
        undoable(s, before, "right end too far");
        s.drag({ s.x(0.3), s.y(69) }, { s.x(1.2), s.y(58) });
        s.drag(right(64), plus(right(64), 100, 0));
        for (int p : { 60, 64, 67 }) expectWithinAbsoluteError(s.note(p).off, 1.5, 1.0e-9, "all the chosen notes");
        undoable(s, before, "a chord");
        for (int d : { 1, 2 }) { s.drag(right(62), plus(right(62), d, 0)); s.drag(left(62), plus(left(62), -d, 0)); }
        s.settle();
        expect(s.notes() == before && ! s.um.canUndo(), "a shaky click changes nothing");
    }

    void testSplit()
    {
        beginTest("Option-click cuts a note where it was clicked");
        Song s; s.ed->setSnapMode(SnapMode::Quarter);
        const auto before = s.notes();
        s.click({ s.x(1.70), s.y(62) }, kAlt);
        expectWithinAbsoluteError(s.note(62).off, 1.70, 0.006);
        expect(s.note(62, 1).on == s.note(62).off && s.note(62, 1).off == 2.0 && s.note(62, 1).vel == 70, "no gap, same strength");
        undoable(s, before, "cut");
        // 2 回目は切り口の上: ダブルクリックとして届いても、切った片方を消さない
        s.twice({ s.x(1.70), s.y(62) }, kAlt);
        expectEquals((int) s.notes().size(), (int) before.size() + 1, "both halves stay after a quick second click");
        expectWithinAbsoluteError(s.note(62, 1).off, 2.0, 1.0e-9);
        undoable(s, before, "two clicks");
        s.click({ s.x(1.5) + 1, s.y(62) }, kAlt);
        s.settle();
        expect(s.notes() == before && ! s.um.canUndo(), "too close to the end");
    }

    void testVelocityBars()
    {
        beginTest("bars below: one note or all the chosen notes");
        Song s;
        const auto before = s.notes();
        const auto p = s.bar(62);
        for (int d : { 1, 2 }) s.drag(p, plus(p, d, -d));
        s.click(p); s.settle();
        expect(s.notes() == before && ! s.um.canUndo(), "a click, even a shaky one, does not change the strength");
        s.drag(p, { p.x, s.laneTop() + 6 });
        expect(s.note(62).vel > 110, "up is stronger");
        for (int q : { 60, 64, 67, 65 }) expect(s.note(q).vel == [&] { for (auto& n : before) if (n.pitch == q) return n.vel; return -1; }(), "the others stay");
        undoable(s, before, "one bar");
        s.drag(p, { p.x, s.ed->getHeight() + 50 });
        expectEquals(s.note(62).vel, 1, "never silent");
        undoable(s, before, "to the bottom");
        s.click(s.middle(s.note(62))); s.click(s.middle(s.note(65)), kShift);
        s.settle(); s.um.clearUndoHistory();
        s.drag(p, { p.x, p.y - 4 });
        const int up = s.note(62).vel - 70;
        expect(up != 0 && std::abs(s.note(65).vel - juce::jlimit(1, 127, 90 + up)) <= 1, "both by the same amount");
        expect(s.note(60).vel == 100, "not the ones that are not chosen");
        undoable(s, before, "two bars");
    }

    void testVelocityFromNotes()
    {
        beginTest("Cmd+Shift drag on a note changes its strength");
        Song s;
        const auto before = s.notes();
        const auto p = s.middle(s.note(64));
        s.drag(p, plus(p, 0, -30), kCmd | kShift);
        expect(std::abs(s.note(64).vel - (80 + 25)) <= 1, "30 pixels = a fifth of the range");
        expect(s.note(60).vel == 100 && s.note(67).vel == 60 && s.note(64).on == 0.5, "only this note of the chord");
        undoable(s, before, "one note");
        s.drag({ s.x(0.3), s.y(69) }, { s.x(1.2), s.y(58) });
        s.drag(p, plus(p, 0, 15), kCmd | kShift);
        expect(std::abs(s.note(60).vel - 87) <= 1 && std::abs(s.note(64).vel - 67) <= 1 && std::abs(s.note(67).vel - 47) <= 1, "the whole chord");
        undoable(s, before, "the chord");
    }

    void testRamp()
    {
        beginTest("a line over the bars");
        Song s;
        const auto before = s.notes();
        const int top = s.laneTop(), bottom = s.ed->getHeight() - 12;
        const juce::Point<int> a { s.x(0.3), bottom - 4 }, b { s.x(3.2), top + 8 };
        s.drag(a, b);
        expect(s.note(60).vel < s.note(62).vel && s.note(62).vel < s.note(65).vel, "rising");
        expect(s.note(60).vel == s.note(64).vel, "same time, same strength");
        const auto rising = s.notes();
        undoable(s, before, "rising line");
        s.drag(b, a); s.settle();
        expect(s.notes() == rising, "the same line drawn from the right");
        undoable(s, before, "from the right");
        // 行き過ぎてから戻した分は、元の強さのまま
        s.c().mouseDown(s.ev(a, 0)); s.c().mouseDrag(s.ev(b, 0)); s.c().mouseDrag(s.ev({ s.x(1.2), top + 8 }, 0)); s.c().mouseUp(s.ev({ s.x(1.2), top + 8 }, 0));
        expect(s.note(62).vel == 70 && s.note(65).vel == 90, "notes the line no longer covers get their strength back");
        expect(s.note(60).vel != 100, "the covered ones change");
        undoable(s, before, "pulled back");
        s.drag(a, plus(a, 2, 1)); s.settle();
        expect(s.notes() == before && ! s.um.canUndo(), "a shaky click");
    }

    // 下のレーン: 0 = 強さ, 1 = ピッチベンド, 2 = モジュレーション, 3 = エクスプレッション, 4 = パン, 5 = サスティーン
    static std::vector<std::pair<double, int>> points(const Song& s, int lane)
    {
        static const int cc[] { -1, -1, 1, 11, 10, 64 };
        std::vector<std::pair<double, int>> v;
        for (auto* e : s.clip.getSequence())
        {
            const auto& m = e->message;
            if (lane == 1 ? m.isPitchWheel() : m.isControllerOfType(cc[lane]))
                v.emplace_back(m.getTimeStamp(), lane == 1 ? m.getPitchWheelValue() : m.getControllerValue());
        }
        return v;
    }

    void testLanePoints()
    {
        beginTest("every lane below: draw, grab, erase, choose and delete");
        for (int lane = 1; lane <= 5; ++lane)
        {
            const juce::String name = "lane " + juce::String(lane) + ": ";
            Song s; s.ed->setSnapMode(SnapMode::Quarter); s.ed->showLane((ControlKind) lane);
            const auto before = s.notes();
            const int top = s.laneTop() + 6, bottom = s.ed->getHeight() - 12 - 6, full = lane == 1 ? 16383 : 127;
            s.drag({ s.x(1.02), top }, { s.x(3.02), top }, kCmd); s.settle();
            auto v = points(s, lane);
            expect(v.size() >= 2 && v.front() == std::pair<double, int> { 1.0, full } && v.back() == std::pair<double, int> { 3.0, full }, name + "a line at the top");
            for (auto& p : v) expect(p.second == full && std::abs(p.first * 2.0 - std::round(p.first * 2.0)) < 1.0e-9, name + "on the grid");
            s.key('Z', kCmd); expect(points(s, lane).empty(), name + "one undo");
            s.key('Z', kCmd | kShift); expect(points(s, lane) == v, name + "redo");
            for (int other = 1; other <= 5; ++other) if (other != lane) expect(points(s, other).empty(), name + "other lanes stay empty");

            // 点をつかむ: 手ぶれでは動かず、動かせば値と時刻が変わる
            const juce::Point<int> p { s.x(1.0), top };
            s.um.clearUndoHistory();
            s.drag(p, plus(p, 2, 2)); s.click(p); s.settle();
            expect(points(s, lane) == v && ! s.um.canUndo(), name + "a shaky click on a point");
            s.drag(p, { s.x(0.52), bottom }); s.settle();
            auto moved = points(s, lane);
            expect(moved.size() == v.size() && moved.front() == std::pair<double, int> { 0.5, 0 }, name + "the point follows");
            s.key('Z', kCmd); expect(points(s, lane) == v, name + "undo the point");
            s.drag(p, { s.x(3.0), bottom }); s.settle();
            moved = points(s, lane);
            expect(moved.size() == v.size() - 1 && moved.back() == std::pair<double, int> { 3.0, 0 }, name + "dropped on another point: one stays");
            s.key('Z', kCmd); expect(points(s, lane) == v, name + "undo the drop");
            s.drag(p, { s.x(1.23), bottom }, 0); s.settle(); s.key('Z', kCmd);

            // 範囲を選んで Delete / Option で消す
            s.drag({ s.x(2.8), bottom - 10 }, { s.x(3.3), bottom - 10 }); expect(s.ed->getScene().laneRange.active);
            s.key(juce::KeyPress::deleteKey); s.settle();
            expect(points(s, lane).size() == v.size() - 1 && points(s, lane).back().first < 2.8, name + "delete the range");
            expect(s.notes() == before && ! s.ed->getScene().laneRange.active, name + "the notes stay");
            s.key('Z', kCmd); expect(points(s, lane) == v, name + "undo the delete");
            s.drag({ s.x(0.9), bottom - 10 }, { s.x(1.3), bottom - 10 }, kAlt); s.settle();
            expect(points(s, lane).front().first > 1.3, name + "Option erases");
            s.key('Z', kCmd); expect(points(s, lane) == v, name + "undo the erase");
            s.drag({ s.x(2.8), bottom - 10 }, { s.x(3.3), bottom - 10 }); s.click({ s.x(4.0), bottom - 10 });
            expect(! s.ed->getScene().laneRange.active, name + "a click clears the range");
        }
    }

    void testValueEntry()
    {
        beginTest("typing a value into the lane below");
        struct Case { int lane; const char* start; const char* typed; int value; };
        for (auto& k : { Case { 1, "0", "-8192", 0 }, { 1, "0", "4096", 12288 }, { 1, "0", "99999", 16383 }, { 2, "0", "77", 77 },
                         { 3, "127", "300", 127 }, { 4, "64", "-5", 0 }, { 5, "0", "127", 127 } })
        {
            const juce::String name = "lane " + juce::String(k.lane) + " " + k.typed + ": ";
            Song s; s.ed->setSnapMode(SnapMode::Quarter); s.ed->showLane((ControlKind) k.lane);
            const auto before = s.notes();
            const juce::Point<int> p { s.x(2.04), s.laneMiddle() };
            const auto box = [&] { return valueBox(*s.ed); };
            const auto press = [&](int key) { box()->keyPressed(juce::KeyPress(key)); s.settle(); s.settle(); };
            s.twice(p); expect(box() != nullptr, name + "the box opens"); if (box() == nullptr) continue;
            expectEquals(box()->getText(), juce::String(k.start), name + "with the value there now");
            box()->setText(k.typed); press(juce::KeyPress::returnKey);
            expect(box() == nullptr, name + "Enter closes the box");
            expect(points(s, k.lane) == std::vector<std::pair<double, int>> { { 2.0, k.value } }, name + "the value is on the grid");
            expect(s.notes() == before);
            s.key('Z', kCmd); expect(points(s, k.lane).empty(), name + "undo");
            s.key('Z', kCmd | kShift);
            s.twice(p); box()->setText("5"); press(juce::KeyPress::escapeKey);
            expect(box() == nullptr && points(s, k.lane).size() == 1 && points(s, k.lane)[0].second == k.value, name + "Esc changes nothing");
            s.twice(p); box()->setText("5"); box()->focusLost(juce::Component::focusChangedByMouseClick); s.settle(); s.settle();
            expect(box() == nullptr && points(s, k.lane)[0].second == k.value, name + "nor does clicking elsewhere");
            s.twice(p); box()->setText("  "); press(juce::KeyPress::returnKey);
            expect(points(s, k.lane)[0].second == k.value, name + "nor does an empty box");
            s.twice(p); box()->setText("9"); press(juce::KeyPress::returnKey);
            expectEquals((int) points(s, k.lane).size(), 1, name + "typed again: replaced, not doubled");
            s.twice(p); s.ed->showLane((ControlKind) 0);   // 開いたまま別のレーンへ
            s.picture();
        }
        Song s; s.ed->showLane((ControlKind) 1);
        for (int mods : { kCmd, kAlt }) { s.twice({ s.x(2.0), s.laneMiddle() }, mods); expect(valueBox(*s.ed) == nullptr, "not while drawing or erasing"); }
        s.key('D'); s.twice({ s.x(2.0), s.laneMiddle() }); expect(valueBox(*s.ed) == nullptr, "nor with the pen");
        s.key('D'); s.ed->showLane((ControlKind) 0); s.twice({ s.x(2.2), s.laneMiddle() }); expect(valueBox(*s.ed) == nullptr, "nor for the strength");
    }

    void testAudition()
    {
        beginTest("the keyboard plays while the button is held");
        using Heard = std::vector<std::pair<int, bool>>;
        Song s;
        const auto before = s.notes();
        s.c().mouseDown(s.ev({ 20, s.y(60) }, 0)); expect(s.heard == Heard { { 60, true } });
        s.c().mouseDrag(s.ev({ 24, s.y(60) }, 0)); expect(s.heard.size() == 1, "the same key does not start again");
        s.c().mouseDrag(s.ev({ 20, s.y(62) }, 0)); s.c().mouseUp(s.ev({ 20, s.y(62) }, 0));
        expect(s.heard == Heard { { 60, true }, { 60, false }, { 62, true }, { 62, false } }, "sliding to another key");
        s.settle(); expect(s.notes() == before && ! s.um.canUndo());
        // 押したまま窓が閉じられた
        s.heard.clear();
        s.c().mouseDown(s.ev({ 20, s.y(64) }, 0));
        s.ed.reset();
        expect(s.heard == Heard { { 64, true }, { 64, false } }, "closing the window stops the sound");
    }

    void testNotePreview()
    {
        beginTest("clicking a note plays it for its length");
        Song s;
        s.put(72, 4.0, 4.06, 100); s.loaded();
        const auto wait = [&](int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); };
        s.click({ s.x(4.03), s.y(72) });
        expect(! s.heard.empty() && s.heard.front() == std::pair<int, bool> { 72, true });
        for (int i = 0; i < 100 && s.stillSounding() > 0; ++i) wait(10);
        expect(s.heard == std::vector<std::pair<int, bool>> { { 72, true }, { 72, false } }, "and stops by itself");
        s.heard.clear();
        s.click(s.middle(s.note(60))); s.click(s.middle(s.note(62)));
        expectEquals(s.stillSounding(), 1, "the next note stops the one before");
        s.ed.reset();
        expectEquals(s.stillSounding(), 0, "closing the window stops the sound");
        wait(600);
        expectEquals(s.stillSounding(), 0);
    }

    void testRuler()
    {
        beginTest("ruler: a click moves the playhead, an up-down drag zooms");
        Song s;
        std::vector<double> asked; s.ed->onSeek = [&](double t) { asked.push_back(t); };
        const juce::Point<int> p { s.x(2.0), 36 };
        s.click(p);
        expect(asked.size() == 1 && std::abs(asked[0] - 2.0) < 0.006 && s.ed->getScene().playhead == asked[0]);
        const double pps = s.ed->getScene().layout.pixelsPerSec;
        s.ed->getScene().layout.scrollX = 100;
        const auto at = [&](juce::Point<int> q) { return (q.x - 48 + s.ed->getScene().layout.scrollX) / s.ed->getScene().layout.pixelsPerSec; };
        const double under = at(p);
        s.drag(p, plus(p, 0, 60));
        expect(s.ed->getScene().layout.pixelsPerSec > pps * 1.8, "down = larger");
        expectWithinAbsoluteError(at(p), under, 0.006, "the time under the pointer stays");
        s.drag(p, plus(p, 0, -60));
        expectWithinAbsoluteError(s.ed->getScene().layout.pixelsPerSec, pps, 0.01, "and back");
        s.drag(p, plus(p, 0, 5000));  expectEquals(s.ed->getScene().layout.pixelsPerSec, 4000.0);
        s.drag(p, plus(p, 0, -5000)); expectEquals(s.ed->getScene().layout.pixelsPerSec, 20.0);
        expectEquals((int) asked.size(), 1, "zooming does not move the playhead");
        s.click({ s.ed->getWidth() / 2, 5 }); s.click({ 20, 36 });
        expectEquals((int) asked.size(), 1, "nor does the tool bar or the corner");
    }

    void testLaneHeight()
    {
        beginTest("the lane below can be made taller and fits a small window");
        Song s;
        std::vector<int> saved; s.ed->onVelocityAreaResized = [&](int h) { saved.push_back(h); };
        const auto border = [&] { return juce::Point<int> { 600, s.laneTop() }; };
        s.drag(border(), plus(border(), 0, -100));
        expect(s.ed->getScene().layout.laneHeight() == 180 && saved == std::vector<int> { 180 });
        s.ed->setSize(1400, 300);
        expectEquals(s.ed->getScene().layout.laneHeight(), 300 - 48 - 100, "a low window keeps some grid");
        s.ed->setSize(1400, 120);
        expectEquals(s.ed->getScene().layout.laneHeight(), 40);
        s.ed->setSize(1400, 560);
        expectEquals(s.ed->getScene().layout.laneHeight(), 180, "and the chosen height comes back");
        expectEquals((int) saved.size(), 1, "a small window is not saved as the choice");
        s.drag(border(), plus(border(), 0, -900)); expectEquals(s.ed->getScene().layout.laneHeight(), 400);
        s.drag(border(), plus(border(), 0,  900)); expectEquals(s.ed->getScene().layout.laneHeight(), 40);
        expect(saved == std::vector<int> { 180, 400, 40 });
        PianoRollEditor fresh(s.clip, 120.0);
        fresh.setVelocityAreaHeight(200); fresh.setSize(900, 600);
        expectEquals(fresh.getScene().layout.laneHeight(), 200, "a saved height set before the window opens");
    }

    void testWheel()
    {
        beginTest("wheel: scroll, zoom and stop at the ends");
        Song s;
        auto& x = s.ed->getScene().layout.scrollX; auto& y = s.ed->getScene().layout.scrollY; auto& pps = s.ed->getScene().layout.pixelsPerSec; auto& rows = s.ed->getScene().layout.pitchHeight;
        const juce::Point<int> p { 700, 300 };
        const int y0 = y;
        s.wheel(p, 0, -1.0f); expectEquals(y, y0 + 60);
        s.wheel(p, 0, 1.0f);  expectEquals(y, y0);
        for (int i = 0; i < 100; ++i) s.wheel(p, 0, -0.01f);
        expect(std::abs(y - y0 - 60) <= 1, "slow finger movements add up");
        for (int i = 0; i < 100; ++i) s.wheel(p, 0, -5.0f);
        expect(s.y(0) - 6 + rows == s.laneTop(), "the lowest key ends at the lane");
        for (int i = 0; i < 100; ++i) s.wheel(p, 0, 5.0f);
        expectEquals(y, 0);
        for (int i = 0; i < 200; ++i) s.wheel(p, -5.0f, 0);
        expect(x > 0 && x == furthestScroll(*s.ed), "stops at the right end");
        auto& bar = *childOf<juce::ScrollBar>(*s.ed);
        expectWithinAbsoluteError(bar.getCurrentRangeStart(), (double) x, 1.0, "the bar shows the same place");
        expectWithinAbsoluteError(bar.getCurrentRange().getEnd(), bar.getMaximumRangeLimit(), 1.5);
        s.wheel(p, 0, 1.0f, kShift); expectEquals(x, furthestScroll(*s.ed) - 400, "Shift: sideways");
        for (int i = 0; i < 200; ++i) s.wheel(p, 5.0f, 0);
        expectEquals(x, 0);
        x = 400; y = 700;
        const double under = (p.x - 48 + x) / pps;
        s.wheel(p, 0, 1.0f, kCmd);
        expectWithinAbsoluteError(pps, 300.0, 1.0e-6); expectEquals(rows, 14, "Cmd: only the time");
        expectWithinAbsoluteError((p.x - 48 + x) / pps, under, 0.005);
        const int key = s.pitchAt(p.y);
        s.wheel(p, 0, 0.5f, kAlt); expect(rows == 15 && pps > 300.0, "Option: both");
        expect(std::abs(s.pitchAt(p.y) - key) <= 1, "the key under the pointer stays");
        expectWithinAbsoluteError((p.x - 48 + x) / pps, under, 0.006);
        for (int i = 0; i < 80; ++i) s.wheel(p, 0, 1.0f, kAlt);
        expect(rows == 40 && pps == 4000.0);
        for (int i = 0; i < 80; ++i) s.wheel(p, 0, -1.0f, kAlt);
        expect(rows == 6 && pps == 20.0);
        expect(x <= furthestScroll(*s.ed) && y >= 0);
        bar.setCurrentRangeStart(30.0, juce::sendNotificationSync); 
        expect(x == (int) bar.getCurrentRangeStart(), "dragging the bar");

        Scene longClip(120.0);   // 音がまだ無い 2 分のクリップ
        longClip.ed->getScene().layout.scrollX = 0;
        const int most = furthestScroll(*longClip.ed);
        expect(most >= (int) (120.0 * 200.0) - 1352, "the end of a long empty clip can be reached");
    }

    void testFollow()
    {
        beginTest("following the playhead");
        Song s;
        auto& x = s.ed->getScene().layout.scrollX; const auto follows = [&] { return s.ed->isFollowingPlayhead(); };
        std::vector<bool> told; s.ed->onFollowToggled = [&](bool on) { told.push_back(on); };
        s.ed->setPlayheadPosition(1.0); s.ed->setPlayheadPosition(50.0); expectEquals(x, 0, "off: the view stays");
        s.key('F'); expect(told == std::vector<bool> { true } && s.ed->getToolbar().follow.getToggleState());
        s.ed->setPlayheadPosition(51.0); expectEquals(x, 51 * 200 - 24, "on: the next page");
        s.ed->setPlayheadPosition(1.0);  expectEquals(x, 200 - 24, "back at the start");
        s.ed->setPlayheadPosition(0.0);  expectEquals(x, 0);
        s.wheel({ 700, 300 }, -5.0f, 0); expect(! follows() && x == 1000, "scrolled away by hand: wait");
        s.ed->setPlayheadPosition(0.1); expectEquals(x, 1000, "not pulled back");
        s.ed->setPlayheadPosition(5.5); expect(follows(), "the playhead is in view again: follow");
        s.ed->setPlayheadPosition(40.0); expectEquals(x, 40 * 200 - 24);
        s.wheel({ 700, 300 }, 5.0f, 0); s.wheel({ 700, 300 }, 5.0f, 0); expect(! follows());
        s.key('F'); s.key('F'); expect(follows() && told.size() == 3, "turning it off and on follows at once");
        s.ed->setPagingEnabled(false); expect(! s.ed->getToolbar().follow.getToggleState() && told.size() == 3, "set from the preferences: not told again");
        s.ed->setPlayheadPosition(-3.0); s.ed->setPlayheadPosition(-1.0e9); s.picture();
    }

    void testKeysAndBoxes()
    {
        beginTest("keys and the boxes at the top");
        Song s;
        auto& grid = s.ed->getToolbar().grid; auto& step = s.ed->getToolbar().stepLength;
        for (int d = 0; d <= 9; ++d)
        {
            s.key('0' + d, kShift);
            expect((int) s.ed->getNotes().grid.mode == d && grid.getSelectedId() == d + 1, "Shift+" + juce::String(d));
        }
        struct Sign { char c; int d; };
        for (auto& k : { Sign { '!', 1 }, { '"', 2 }, { '@', 2 }, { '#', 3 }, { '$', 4 }, { '%', 5 }, { '&', 6 }, { '^', 6 }, { '\'', 7 }, { '(', 8 }, { '*', 8 }, { ')', 9 } })
        {
            s.key(k.c, kShift); expectEquals((int) s.ed->getNotes().grid.mode, k.d, "keyboards that send the sign");
        }
        grid.setSelectedId((int) SnapMode::Half + 1, juce::sendNotificationSync);
        expect(s.ed->getNotes().grid.mode == SnapMode::Half, "choosing in the box");
        int played = 0; s.ed->onTogglePlay = [&] { ++played; };
        s.key(juce::KeyPress::spaceKey); expectEquals(played, 1);
        s.c().mouseDown(s.ev(s.middle(s.note(60)), 0)); s.key(juce::KeyPress::spaceKey); expectEquals(played, 2, "also while dragging");
        s.key(juce::KeyPress::deleteKey); s.c().mouseUp(s.ev(s.middle(s.note(60)), 0)); expect(s.note(60).pitch == 60, "but no edits while dragging");
        expect(! s.ed->keyPressed(juce::KeyPress('K')), "other keys go on to the main window");

        s.key('I'); expect(! s.ed->isStepInputActive(), "no keyboard, no step input");
        s.ed->setMidiInputAvailable(true); s.key('I');
        expect(s.ed->isStepInputActive() && step.isVisible() && step.getSelectedId() == (int) SnapMode::Half + 1, "the length starts from the grid");
        step.setSelectedId((int) SnapMode::Sixteenth + 1, juce::sendNotificationSync);
        const double from = s.ed->getScene().step.position();
        s.key(juce::KeyPress::rightKey); expectWithinAbsoluteError(s.ed->getScene().step.position(), from + 0.125, 1.0e-9);
        s.key('I'); s.key('0' + 3, kShift); s.key('I');
        expectEquals(step.getSelectedId(), (int) SnapMode::Sixteenth + 1, "a chosen length is kept");
        s.ed->setMidiInputAvailable(false); expect(! s.ed->isStepInputActive() && ! step.isVisible() && ! s.ed->getToolbar().step.isVisible(), "unplugged");
        s.ed->setTooltipsEnabled(true); s.ed->setTooltipsEnabled(true); s.ed->setTooltipsEnabled(false);

        // 録音中などは、共有の「元に戻す」を受け付けない
        Song u; const auto before = u.notes();
        int told = 0; bool allowed = false;
        u.ed->undoAllowed = [&] { return allowed; };
        u.ed->onUndoRedo = [&] { ++told; };
        u.click(u.middle(u.note(62))); u.key(juce::KeyPress::upKey); u.settle();
        const auto after = u.notes(); expect(! (after == before));
        u.key('Z', kCmd); expect(u.notes() == after && told == 0, "not now");
        allowed = true;
        u.key('Z', kCmd); expect(u.notes() == before && told == 1);
        allowed = false; u.key('Y', kCmd); expect(u.notes() == before && told == 1);
        allowed = true;  u.key('Y', kCmd); expect(u.notes() == after && told == 2);
        u.key('Y', kCmd); expectEquals(told, 2, "nothing left to redo");
    }

    void testHover()
    {
        beginTest("pointer shapes and values while hovering");
        using C = juce::MouseCursor;
        Song s; s.ed->setSnapMode(SnapMode::Quarter);
        const auto n = s.middle(s.note(62));
        const juce::Point<int> empty { s.x(4.0), s.y(70) }, lane { s.x(4.0), s.laneMiddle() };
        expect(s.hover(n) == C::DraggingHandCursor);
        expect(s.hover({ s.x(1.5) + 1, s.y(62) }) == C::LeftRightResizeCursor && s.hover({ s.x(2.0) - 1, s.y(62) }) == C::LeftRightResizeCursor);
        expect(s.hover(n, kAlt) == C::IBeamCursor && s.hover(n, kCmd | kShift) == C::UpDownResizeCursor);
        expect(s.hover(empty) == C::NormalCursor && s.hover(empty, kCmd) == C::CrosshairCursor);
        expect(s.hover({ 600, s.laneTop() }) == C::UpDownResizeCursor);
        s.key('D'); expect(s.hover(empty) == C::CrosshairCursor); s.key('D');
        s.ed->getScene().layout.scrollX = 320;   // 62 が鍵盤の裏へ
        expect(s.hover({ 30, s.y(62) }) == C::NormalCursor, "a note behind the keyboard is not shown as grabbable");
        s.ed->getScene().layout.scrollX = 0;
        s.hover(s.bar(62)); expectEquals(s.readout(), juce::String("70"));
        s.hover(lane);      expect(s.readout().isEmpty(), "no bar here");
        s.hover(s.bar(62)); s.c().mouseExit(s.ev(lane, 0)); expect(s.readout().isEmpty());

        const char* standard[] { "", "0", "0", "127", "C", "OFF" };
        for (int k = 1; k <= 5; ++k)
        {
            s.ed->showLane((ControlKind) k);
            expect(s.hover(lane) == C::NormalCursor); expectEquals(s.readout(), juce::String(standard[k]), "lane " + juce::String(k));
            for (int mods : { kCmd, kAlt }) expect(s.hover(lane, mods) == C::CrosshairCursor);
            s.click({ s.x(3.0), s.laneTop() + 6 }, kCmd);
            expect(s.hover({ s.x(3.0), s.laneTop() + 6 }) == C::PointingHandCursor, "a point");
            s.hover(lane); const auto high = s.readout();
            const char* full[] { "", "+8191", "127", "127", "R63", "ON" };
            expectEquals(high, juce::String(full[k]), "the value stays until the next point");
            s.click({ s.x(3.0), s.ed->getHeight() - 18 }, kCmd);
            const char* none[] { "", "-8192", "0", "0", "L64", "OFF" };
            s.hover(lane); expectEquals(s.readout(), juce::String(none[k]));
            s.hover(empty); expect(s.readout().isEmpty(), "gone when the pointer leaves the lane");
        }
        s.ed->modifierKeysChanged(juce::ModifierKeys(kCmd));
    }

    void testPainting()
    {
        beginTest("what the screen shows");
        Song s; s.ed->setSnapMode(SnapMode::Quarter);
        const auto plain = s.picture();
        const auto changes = [&](const char* what, int atLeast)
        {
            const int d = differentPixels(plain, s.picture());
            expect(d >= atLeast, juce::String(what) + ": " + juce::String(d));
        };
        expectEquals(differentPixels(plain, s.picture()), 0, "drawing twice gives the same picture");
        s.click(s.middle(s.note(62))); changes("a chosen note", 50); s.unselect();
        s.c().mouseDown(s.ev({ s.x(3.5), s.y(71) }, 0)); s.c().mouseDrag(s.ev({ s.x(4.5), s.y(66) }, 0));
        changes("the frame", 300); s.c().mouseUp(s.ev({ s.x(4.5), s.y(66) }, 0));
        const juce::Point<int> a { s.x(3.4), s.ed->getHeight() - 20 }, b { s.x(5.0), s.laneTop() + 10 };
        s.c().mouseDown(s.ev(a, 0)); s.c().mouseDrag(s.ev(b, 0)); changes("the line over the bars", 150); s.c().mouseUp(s.ev(b, 0));
        s.c().mouseDown(s.ev({ 20, s.y(66) }, 0)); changes("a pressed key", 100); s.c().mouseUp(s.ev({ 20, s.y(66) }, 0));
        expectEquals(differentPixels(plain, s.picture()), 0, "everything is gone afterwards");
        s.ed->setPlayheadPosition(1.2); changes("the playhead", 200); s.ed->setPlayheadPosition(-1.0e9);
        setStepInput(*s.ed, true); changes("the step position", 200); setStepInput(*s.ed, false);
        for (int k = 1; k <= 5; ++k)
        {
            s.ed->showLane((ControlKind) k);
            const auto empty = s.picture();
            s.drag({ s.x(1.0), s.laneTop() + 8 }, { s.x(3.0), s.ed->getHeight() - 20 }, kCmd);
            const auto drawn = s.picture();
            expect(differentPixels(empty, drawn) > 100, "values of lane " + juce::String(k));
            s.drag({ s.x(1.5), s.laneMiddle() + 20 }, { s.x(2.5), s.laneMiddle() + 20 });
            if (s.ed->getScene().laneRange.active) expect(differentPixels(drawn, s.picture()) > 1000, "the chosen range");
        }
        s.ed->showLane((ControlKind) 0);
        for (auto size : { juce::Point<int> { 60, 60 }, { 200, 150 }, { 1, 1 }, { 2600, 1400 } }) { s.ed->setSize(size.x, size.y); if (size.x > 1) s.picture(); }
        s.ed->setSize(1400, 560);
        for (double z : { 20.0, 4000.0 }) { s.ed->getScene().layout.pixelsPerSec = z; s.picture(); }
    }

    void testSamePlace()
    {
        beginTest("two notes on the same place become one");
        for (bool longerMoves : { false, true })
        {
            Scene s;
            s.put(60, 1.0, longerMoves ? 1.5 : 2.0, 90);
            s.put(62, 1.0, longerMoves ? 2.0 : 1.5, 50);
            s.loaded();
            s.click(s.middle(s.notes().back()));
            s.key(juce::KeyPress::downKey); s.key(juce::KeyPress::downKey); s.settle();
            const auto left = s.notes();
            expectEquals((int) left.size(), 1);
            expect(left[0] == RollNote { 60, 1.0, 2.0, longerMoves ? 50 : 90 }, "the longer one stays");
            s.um.undo();
            expectEquals((int) s.notes().size(), 2, "undo brings both back");
        }
        Scene s; s.ed->setSnapMode(SnapMode::Quarter);
        s.put(60, 1.03, 1.3, 90); s.put(60, 1.4, 1.45, 50); s.put(64, 1.1, 1.4, 50); s.loaded();
        s.key('q'); s.settle();
        const auto n = s.notes();
        for (const auto& one : n) expect(one.len() > 0.02, "no empty notes after quantising");
    }

    void testCorner()
    {
        beginTest("the corner above the keyboard does not take hidden notes");
        Song s;
        const auto before = s.notes();
        s.ed->getScene().layout.scrollX = s.x(s.note(62).on) - 20;                        // 音が鍵盤と小節番号の裏に来るように
        s.ed->getScene().layout.scrollY += s.y(62) - 36;
        const juce::Point<int> corner { s.x(s.note(62).on) + 8, s.y(62) };
        expect(corner.x < 48 && corner.y > 26 && corner.y < 48, "setup");
        s.drag(corner, corner.translated(200, 60)); s.settle();
        expect(s.notes() == before && s.ed->getNotes().selected.empty());
    }
};

static PianoRollScreenTests pianoRollScreenTests;

} // namespace
