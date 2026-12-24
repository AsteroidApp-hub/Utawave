// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// ピアノロールの作り直しで、見た目と動きが変わっていないことを確かめるためのテスト。
// でたらめな場所・修飾キー・道具で、押す/動かす/離す/ダブルクリック/ホイール/キー を続け、1 回ごとに画面の画像と
// 音符・コントロールの指紋を取る。
//   ・ふだんは同じ操作を 2 回して、記録が同じになることと、壊れた音符ができないことを見る
//   ・UTAWAVE_ROLL_TRACE=ファイル で書き出し、作り直しの前後で比べる。種: UTAWAVE_ROLL_SEEDS=開始,個数

#include <JuceHeader.h>
#include "PianoRollTestScene.h"
#include "PictureHash.h"

namespace
{

class PianoRollTraceTests : public juce::UnitTest
{
public:
    PianoRollTraceTests() : juce::UnitTest("PianoRoll same touch, same screen") {}

    void runTest() override
    {
        const auto env   = [](const char* n, const char* d) { return juce::SystemStats::getEnvironmentVariable(n, d); };
        const auto out   = env("UTAWAVE_ROLL_TRACE", "");
        const auto seeds = juce::StringArray::fromTokens(env("UTAWAVE_ROLL_SEEDS", "1,4"), ",", "");
        beginTest("random touches");
        juce::StringArray all;
        for (int i = 0; i < seeds[1].getIntValue(); ++i)
        {
            const auto a = run(seeds[0].getIntValue() + i);
            if (out.isNotEmpty()) { all.addArray(a); continue; }
            const auto b = run(seeds[0].getIntValue() + i);
            for (int n = 0; n < juce::jmax(a.size(), b.size()); ++n)
                if (a[n] != b[n]) { expect(false, "the second time was different: " + a[n] + " / " + b[n]); break; }
        }
        if (out.isNotEmpty()) juce::File(out).replaceWithText(all.joinIntoString("\n") + "\n");
    }

private:
    juce::StringArray run(int seed)
    {
        const bool full = juce::SystemStats::getEnvironmentVariable("UTAWAVE_ROLL_FULL", "").isNotEmpty();   // 音符もそのまま書く
        juce::Random r(seed);
        Scene s(6.0);
        for (int i = 0; i < 14; ++i)
        {
            const double on = 0.25 * r.nextInt(20);
            s.put(50 + (i * 5) % 28, on, on + 0.1 + 0.1 * r.nextInt(12), 20 + r.nextInt(108));
        }
        for (int i = 0; i < 8; ++i)
        {
            const double at = 0.4 * r.nextInt(14);
            s.clip.getSequence().addEvent(juce::MidiMessage::controllerEvent(1, i % 2 ? 1 : 64, r.nextInt(128)), at);
            s.clip.getSequence().addEvent(juce::MidiMessage::pitchWheel(1, r.nextInt(16384)), at + 0.1);
        }
        AppSettings t;
        t.meterNumerator = 2 + r.nextInt(5);
        t.initialBpm = 70.0 + r.nextInt(100);
        if (r.nextBool()) t.bpmChanges = { { 5.0, 90.0 + r.nextInt(60) } };
        s.ed->setTiming(t);
        s.ed->setMidiInputAvailable(true);
        juce::String calls;
        s.ed->onPreviewNote = [&](int note, float, bool on) { if (on) calls << "+" << note; };   // 止める合図は時間で届くので記録しない
        s.ed->onSeek        = [&](double at) { calls << "s" << juce::String(at, 6); };
        s.loaded();
        juce::StringArray lines;
        juce::Component& c = *s.ed;
        const int mods[] = { 0, 0, 0, 0, kShift, kCmd, kAlt, kCmd | kShift, kCmd | kAlt, kShift | kAlt };
        const int codes[] = { juce::KeyPress::deleteKey, juce::KeyPress::leftKey, juce::KeyPress::rightKey, juce::KeyPress::upKey, juce::KeyPress::downKey,
                              'a', 'c', 'v', 'x', 'd', 'l', 'q', 'f', 'i', 'd', 'z', '0', '1', '3', '4', '5', '8', juce::KeyPress::escapeKey, juce::KeyPress::backspaceKey };
        auto log = [&](const juce::String& what)
        {
            juce::String notes;
            for (auto& n : s.notes()) notes << n.pitch << ":" << juce::String(n.on, 9) << "-" << juce::String(n.off, 9) << "v" << n.vel << " ";
            notes << "| " << s.rest() << " | " << juce::String(s.clip.getDuration(), 9) << " | " << std::exchange(calls, {});
            lines.add("seed " + juce::String(seed) + " " + what + " " + pictureHash(c) + " " + juce::String::toHexString((juce::int64) notes.hashCode64())
                      + " undo " + juce::String(s.um.getUndoDescriptions().size()) + (full ? " " + notes : juce::String()));
        };
        log("start");
        for (int step = 0; step < 40; ++step)
        {
            const auto somewhere = [&]
            {
                const auto n = s.notes();
                if (! n.empty() && r.nextInt(3) == 0)   // 音符の頭・中・端
                {
                    const auto& one = n[(size_t) r.nextInt((int) n.size())];
                    const double at[] = { one.on + 0.005, (one.on + one.off) * 0.5, one.off - 0.005 };
                    return juce::Point<int>(s.x(at[r.nextInt(3)]), s.y(one.pitch));
                }
                switch (r.nextInt(6))
                {
                    case 0:  return juce::Point<int>(r.nextInt(44), 60 + r.nextInt(380));                                   // 鍵盤
                    case 1:  return juce::Point<int>(50 + r.nextInt(1300), r.nextInt(50));                                   // ボタンの段・小節番号
                    case 2:  return juce::Point<int>(r.nextInt(1390), c.getHeight() - 5 - r.nextInt(110));                    // 下の欄
                    default: return juce::Point<int>(50 + r.nextInt(1300), 50 + r.nextInt(380));                             // 音符の面
                }
            };
            const int kind = r.nextInt(12), mod = mods[r.nextInt(10)];
            const auto a = somewhere();
            juce::String what = juce::String(step) + " k" + juce::String(kind) + " m" + juce::String(mod) + " " + a.toString();
            if (kind < 7)
            {
                c.mouseMove(s.ev(a, mod, 0));
                log(what + " move");
                c.mouseDown(s.ev(a, mod));
                log(what + " down");
                const auto b = somewhere();
                const int moves = r.nextInt(4);
                for (int i = 1; i <= moves; ++i) { c.mouseDrag(s.ev(r.nextInt(4) == 0 ? a + juce::Point<int>(1, 1) : a + (b - a) * i / moves, mod)); log(what + " drag"); }
                c.mouseUp(s.ev(moves > 0 ? b : a, mod));
                if (kind == 6) c.mouseDoubleClick(s.ev(a, mod));
            }
            else if (kind == 7)
            {
                juce::MouseWheelDetails w; w.deltaX = 0.0f; w.deltaY = r.nextFloat() - 0.5f; w.isReversed = w.isSmooth = w.isInertial = false;
                c.mouseWheelMove(s.ev(a, mod, 0), w);
            }
            else if (kind == 8)
            {
                const int which = r.nextInt(6);
                what << " tool " << which;
                if (which == 0)      s.ed->getToolbar().pen.setToggleState(r.nextBool(), juce::sendNotificationSync);
                else if (which == 1) s.ed->showLane((ControlKind) (r.nextInt(6)));
                else if (which == 2) setStepInput(*s.ed, r.nextBool());
                else if (which == 3) s.ed->setPlayheadPosition(4.0 + r.nextDouble() * 6.0);
                else if (which == 4) c.setSize(500 + r.nextInt(900), 300 + r.nextInt(300));
                else                 { const int note = 50 + r.nextInt(30); s.ed->handleStepInputMidi(note, 0.7f, true); s.ed->handleStepInputMidi(note, 0.0f, false); }
            }
            else if (kind == 9)
            {
                const int which = r.nextInt(4);
                what << " command " << which;
                if (which == 0)      s.ed->getNotes().quantizeEnds();
                else if (which == 1) s.ed->getNotes().equalizeLengths();
                else if (which == 2) s.ed->getNotes().resolveOverlaps();
                else                 { if (s.um.canUndo()) s.um.undo(); }
            }
            else { const int k = codes[r.nextInt((int) std::size(codes))]; what << " key " << k; s.key(k, mod); }
            s.settle();
            log(what);
            for (auto& n : s.notes()) expect(n.on >= -1.0e-9 && n.off <= s.clip.getDuration() + 1.0e-6 && n.off >= n.on, "broken note after " + lines[lines.size() - 1]);
        }
        return lines;
    }
};
static PianoRollTraceTests pianoRollTraceTests;

} // namespace
