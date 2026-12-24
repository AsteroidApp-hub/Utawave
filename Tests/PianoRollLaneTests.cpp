// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — ピアノロール下部コントロールレーンのユニットテスト
//
// PianoRollEditor を実サイズでヘッドレス構築し、合成 MouseEvent で mouseDown/Drag/Up を
// 直接駆動して「レーンの操作体系」を固定する:
//   ・素のドラッグ = 範囲選択 (値は書かない・誤クリック防止)
//   ・Cmd+ドラッグ = 描画 / ペンツール (D) 中は Cmd 不要で素のドラッグでも描画
//   ・描いた値は mouseUp で MidiClip のシーケンスへ書き戻される (ピッチベンド等)
// レーン切替 / ペン切替はテスト用シーム (sendNotificationSync) で本物のコンボ/ボタン経路を通す。
// expect メッセージは ASCII。

#include <JuceHeader.h>
#include <map>
#include "../Source/UI/PianoRollEditor.h"
#include "../Source/Tracks/MidiClip.h"

namespace
{

class PianoRollLaneTests : public juce::UnitTest
{
public:
    PianoRollLaneTests() : juce::UnitTest("PianoRoll control lanes") {}

    static juce::MouseEvent makeMouse(juce::Component& c, juce::Point<float> pos,
                                      juce::ModifierKeys mods)
    {
        return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(),
                                pos, mods,
                                juce::MouseInputSource::defaultPressure,
                                juce::MouseInputSource::defaultOrientation,
                                juce::MouseInputSource::defaultRotation,
                                juce::MouseInputSource::defaultTiltX,
                                juce::MouseInputSource::defaultTiltY,
                                &c, &c, juce::Time::getCurrentTime(), pos,
                                juce::Time::getCurrentTime(), 1, false);
    }

    static int countPitchWheelEvents(const MidiClip& clip)
    {
        int n = 0;
        const auto& seq = clip.getSequence();
        for (int i = 0; i < seq.getNumEvents(); ++i)
            if (seq.getEventPointer(i)->message.isPitchWheel()) ++n;
        return n;
    }

    void runTest() override
    {
        beginTest("notes hidden outside the clip stay out of edits and are written back as they were");
        {
            MidiClip clip(0.0, 2.0);
            auto add = [&clip](int note, double on, double off)
            {
                auto a = juce::MidiMessage::noteOn(1, note, (juce::uint8) 100); a.setTimeStamp(on);
                auto b = juce::MidiMessage::noteOff(1, note);                   b.setTimeStamp(off);
                clip.getSequence().addEvent(a);
                clip.getSequence().addEvent(b);
            };
            add(60, 0.30, 0.80);   // 範囲内
            add(62, 3.10, 3.50);   // 右端を縮めて隠れた
            add(64, -0.70, -0.20); // 左端を縮めて隠れた
            clip.getSequence().updateMatchedPairs();
            PianoRollEditor ed(clip, 120.0);
            ed.setSize(900, 520);
            ed.setSnapMode(SnapMode::Quarter);
            ed.keyPressed({ 'A', juce::ModifierKeys::commandModifier, 0 });
            ed.keyPressed(juce::KeyPress('Q'));
            std::vector<juce::MidiMessage> playable;
            clip.appendPlayableEvents(playable, 0.0);
            expectEquals((int) playable.size(), 2, "only the visible note sounds after select-all + quantize");
            int hiddenKept = 0;
            const auto& seq = clip.getSequence();
            for (int i = 0; i < seq.getNumEvents(); ++i)
            {
                const auto& m = seq.getEventPointer(i)->message;
                if (m.isNoteOn() && m.getNoteNumber() == 62 && std::abs(m.getTimeStamp() - 3.10) < 1.0e-9) ++hiddenKept;
                if (m.isNoteOn() && m.getNoteNumber() == 64 && std::abs(m.getTimeStamp() + 0.70) < 1.0e-9) ++hiddenKept;
            }
            expectEquals(hiddenKept, 2, "hidden notes are kept where they were");
        }

        beginTest("control lane: plain drag selects, Cmd/pen drags draw");

        MidiClip clip(0.0, 8.0);
        PianoRollEditor ed(clip, 120.0);
        ed.setSize(900, 520);
        ed.setCtrlLaneForTests(1);   // ピッチベンド (CtrlLane::PitchBend)

        // レーン内の点 (velocityH 既定 80 → レーン上端 440。境界 ±4px を避けて中程)
        const juce::Point<float> inLane { 400.0f, 480.0f };
        const auto plain = juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier);
        const auto cmd   = juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier
                                              | juce::ModifierKeys::commandModifier);

        // (1) 素のドラッグ: 値は書かず範囲選択になる
        {
            auto ev = makeMouse(ed, inLane, plain);
            ed.mouseDown(ev);
            ed.mouseUp(ev);
            expect(countPitchWheelEvents(clip) == 0, "plain click writes nothing");
        }

        // (2) Cmd+ドラッグ: 描画される (mouseUp でクリップへ書き戻し)
        {
            auto ev = makeMouse(ed, inLane, cmd);
            ed.mouseDown(ev);
            ed.mouseUp(ev);
            expect(countPitchWheelEvents(clip) > 0, "Cmd+click draws a pitch bend event");
        }

        // (3) ペンツール ON: Cmd 無しの素のドラッグでも描画される
        {
            // 前のイベントを消してから (Option+ドラッグ相当の直接クリアではなくシーケンス初期化)
            clip.getSequence().clear();
            ed.reloadNotesFromClip();

            ed.setPenModeForTests(true);
            expect(ed.getPenModeForTests(), "pen toggle reaches penMode via button path");

            auto ev = makeMouse(ed, inLane, plain);
            ed.mouseDown(ev);
            ed.mouseUp(ev);
            expect(countPitchWheelEvents(clip) > 0, "pen ON: plain drag draws without Cmd");
        }

        // (4) ペンツール ON + Shift: 範囲選択に回る (描画しない)
        {
            clip.getSequence().clear();
            ed.reloadNotesFromClip();
            const auto shift = juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier
                                                  | juce::ModifierKeys::shiftModifier);
            auto down = makeMouse(ed, inLane, shift);
            ed.mouseDown(down);
            auto drag = makeMouse(ed, { 500.0f, 480.0f }, shift);
            ed.mouseDrag(drag);
            ed.mouseUp(drag);
            expect(countPitchWheelEvents(clip) == 0, "pen ON + Shift: selects instead of drawing");
            expect(ed.hasCtrlSelectionForTests(), "pen ON + Shift: range selection active");
        }

        // (5) 既存イベント点の掴み調整: 素のクリックで点を掴み、ドラッグで値/時刻を動かせる
        {
            MidiClip clip(0.0, 8.0);
            PianoRollEditor ed(clip, 120.0);
            ed.setSize(900, 520);
            ed.setCtrlLaneForTests(1);   // ピッチベンド
            // GRID Off にして描画位置をピクセルどおりにする (Shift+0)
            ed.keyPressed(juce::KeyPress('0',
                juce::ModifierKeys(juce::ModifierKeys::shiftModifier), 0));
            const juce::Point<float> at { 400.0f, 480.0f };
            const auto plain = juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier);
            const auto cmd   = juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier
                                                  | juce::ModifierKeys::commandModifier);
            // Cmd+クリックで点を 1 つ描く
            {
                auto ev = makeMouse(ed, at, cmd);
                ed.mouseDown(ev);
                ed.mouseUp(ev);
            }
            double t1 = -1.0; int v1 = -1;
            {
                const auto& seq = clip.getSequence();
                for (int i = 0; i < seq.getNumEvents(); ++i)
                    if (seq.getEventPointer(i)->message.isPitchWheel())
                    {
                        t1 = seq.getEventPointer(i)->message.getTimeStamp();
                        v1 = seq.getEventPointer(i)->message.getPitchWheelValue();
                    }
            }
            expect(t1 >= 0.0, "setup: one pitch bend point drawn");
            // 素のクリックで同じ位置を掴んで右上へドラッグ → 時刻が進み値が上がる
            {
                auto down = makeMouse(ed, at, plain);
                ed.mouseDown(down);
                expect(!ed.hasCtrlSelectionForTests(),
                       "grabbing a point does not start range selection");
                auto drag = makeMouse(ed, { 450.0f, 470.0f }, plain);
                ed.mouseDrag(drag);
                ed.mouseUp(drag);
            }
            int nPB = 0; double t2 = -1.0; int v2 = -1;
            {
                const auto& seq = clip.getSequence();
                for (int i = 0; i < seq.getNumEvents(); ++i)
                    if (seq.getEventPointer(i)->message.isPitchWheel())
                    {
                        ++nPB;
                        t2 = seq.getEventPointer(i)->message.getTimeStamp();
                        v2 = seq.getEventPointer(i)->message.getPitchWheelValue();
                    }
            }
            expect(nPB == 1, "dragged point stays a single event");
            expect(t2 > t1 + 1e-6, "drag right moves the event later in time");
            expect(v2 > v1, "drag up raises the value");
        }

        // (6) ステップ入力中: グリッド域の空きクリックで入力カーソルが移動する (GRID スナップ)
        {
            MidiClip clip(0.0, 8.0);
            PianoRollEditor ed(clip, 120.0);
            ed.setSize(900, 520);
            ed.setStepModeForTests(true);
            expect(ed.isStepInputActive(), "step mode toggles via button path");
            expect(ed.getStepPosForTests() == 0.0, "cursor starts at clip head");
            const auto plain = juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier);
            auto ev = makeMouse(ed, { 400.0f, 300.0f }, plain);   // 空きグリッド域
            ed.mouseDown(ev);
            ed.mouseUp(ev);
            const double p = ed.getStepPosForTests();
            expect(p > 0.0, "grid-area click moves the step cursor");
            // 既定 GRID 1/16 @120bpm = 0.125s 倍数へスナップされている
            const double rem = std::abs(p / 0.125 - std::round(p / 0.125));
            expect(rem < 1e-6, "moved cursor is snapped to the grid");
        }

        // (6b) ステップ入力がクリップ末尾に着いたら、クリップを延ばして置き続ける
        // (旧実装は末尾で捨てていて、1 小節のクリップだと 2 小節目以降を入力できなかった)
        {
            MidiClip clip(0.0, 2.0);              // 1 小節 @120bpm
            PianoRollEditor ed(clip, 120.0);
            ed.setSize(900, 520);
            ed.setStepModeForTests(true);
            const int n = 24;                     // 既定 1/16 = 0.125s → 3.0s ぶん
            for (int i = 0; i < n; ++i)
            {
                ed.handleStepInputMidi(60 + (i % 12), 0.8f, true);
                ed.handleStepInputMidi(60 + (i % 12), 0.0f, false);
            }
            int notesIn = 0;
            const auto& seq = clip.getSequence();
            for (int i = 0; i < seq.getNumEvents(); ++i)
                if (seq.getEventPointer(i)->message.isNoteOn()) ++notesIn;
            expect(notesIn == n, "every step-input note is placed (none dropped at the clip end)");
            expect(clip.getDuration() >= 4.0 - 1e-6, "clip grows to the next bar boundary");
        }

        // (7) Cmd+Option = GRID を一時解除したフリー描画 (Cmd のみはグリッドへスナップ)
        {
            const auto cmdOnly = juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier
                                                    | juce::ModifierKeys::commandModifier);
            const auto cmdAlt  = juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier
                                                    | juce::ModifierKeys::commandModifier
                                                    | juce::ModifierKeys::altModifier);
            // x=403 → xToTime = (403-48)/200 = 1.775s。GRID 1/16 (0.125s) なら 1.75 へスナップ
            const juce::Point<float> at { 403.0f, 480.0f };

            auto drawnPBTime = [](const MidiClip& c) -> double
            {
                const auto& seq = c.getSequence();
                for (int i = 0; i < seq.getNumEvents(); ++i)
                    if (seq.getEventPointer(i)->message.isPitchWheel())
                        return seq.getEventPointer(i)->message.getTimeStamp();
                return -1.0;
            };

            MidiClip snapClip(0.0, 8.0);
            {
                PianoRollEditor ed(snapClip, 120.0);
                ed.setSize(900, 520);
                ed.setCtrlLaneForTests(1);
                auto ev = makeMouse(ed, at, cmdOnly);
                ed.mouseDown(ev);
                ed.mouseUp(ev);
            }
            expectWithinAbsoluteError(drawnPBTime(snapClip), 1.75, 1e-6,
                                      "Cmd draw snaps to the grid");

            MidiClip freeClip(0.0, 8.0);
            {
                PianoRollEditor ed(freeClip, 120.0);
                ed.setSize(900, 520);
                ed.setCtrlLaneForTests(1);
                auto ev = makeMouse(ed, at, cmdAlt);
                ed.mouseDown(ev);
                ed.mouseUp(ev);
            }
            expectWithinAbsoluteError(drawnPBTime(freeClip), 1.775, 1e-6,
                                      "Cmd+Option draws free of the grid");
        }

        // (7b) 線を引いたら通った所の値がすべて残る (マウスが進むたびに直前の点を消していて、
        //      最後の 1 点しか残らなかった不具合)
        {
            const auto cmdOnly = juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier
                                                    | juce::ModifierKeys::commandModifier);
            const auto cmdAlt  = juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier
                                                    | juce::ModifierKeys::commandModifier
                                                    | juce::ModifierKeys::altModifier);
            // x=48 が 0 秒・200px/秒。0.5 秒 (148) から 2.0 秒 (448) へ、右下がりに引く
            auto sweep = [&](MidiClip& c, juce::ModifierKeys mods, float xFrom, float xTo, int steps)
            {
                PianoRollEditor ed(c, 120.0);
                ed.setSize(900, 520);
                ed.setCtrlLaneForTests(1);
                auto at = [&](int i)
                {
                    const float f = (float) i / (float) steps;
                    return juce::Point<float>(xFrom + (xTo - xFrom) * f, 455.0f + 40.0f * f);
                };
                ed.mouseDown(makeMouse(ed, at(0), mods));
                for (int i = 1; i <= steps; ++i) ed.mouseDrag(makeMouse(ed, at(i), mods));
                ed.mouseUp(makeMouse(ed, at(steps), mods));
            };
            auto points = [](const MidiClip& c)
            {
                std::vector<std::pair<double, int>> r;
                const auto& seq = c.getSequence();
                for (int i = 0; i < seq.getNumEvents(); ++i)
                    if (seq.getEventPointer(i)->message.isPitchWheel())
                        r.emplace_back(seq.getEventPointer(i)->message.getTimeStamp(),
                                       seq.getEventPointer(i)->message.getPitchWheelValue());
                return r;
            };
            // ゆっくり (1 目盛りに何度も止まる) / 速く (数目盛り飛ぶ) / 右から左
            for (const auto& [from, to, steps] : { std::tuple<float, float, int> { 148.0f, 448.0f, 100 },
                                                   std::tuple<float, float, int> { 148.0f, 448.0f, 4 },
                                                   std::tuple<float, float, int> { 448.0f, 148.0f, 100 } })
            {
                MidiClip c(0.0, 8.0);
                sweep(c, cmdOnly, from, to, steps);
                const auto pts = points(c);
                expectEquals((int) pts.size(), 13, "one value per 1/16 grid line from 0.5s to 2.0s");
                for (size_t i = 0; i < pts.size(); ++i)
                {
                    expectWithinAbsoluteError(pts[i].first, 0.5 + 0.125 * (double) i, 1e-6, "values sit on the grid");
                    if (i > 0)
                        expect(from < to ? pts[i].second <= pts[i - 1].second : pts[i].second >= pts[i - 1].second,
                               "the drawn slope is kept");
                }
            }
            MidiClip freeClip(0.0, 8.0);
            sweep(freeClip, cmdAlt, 148.0f, 448.0f, 60);
            const auto pts = points(freeClip);
            expect(pts.size() >= 60, "a free-hand line keeps its values");
            for (size_t i = 1; i < pts.size(); ++i)
                expect(pts[i].first - pts[i - 1].first <= 0.026, "a free-hand line has no gaps");
        }

        // (8) ノート上の Cmd+Shift+ドラッグ = ベロシティ調整 (和音でも掴んだノートだけ変わる)
        {
            MidiClip clip(0.0, 8.0);
            putNote(clip, 60, 0.5, 1.0, 100);
            putNote(clip, 64, 0.5, 1.0, 100);   // 同時刻の和音 (レーンのバーは重なる)
            PianoRollEditor ed(clip, 120.0);
            ed.setSize(900, 520);
            const auto cmdShift = juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier
                                                     | juce::ModifierKeys::commandModifier
                                                     | juce::ModifierKeys::shiftModifier);
            // ノートの画面 y は内部レイアウト依存なので、グリッド域を走査して掴めた所で確定する
            // (空振りは Cmd+Shift ではラバーバンドになるだけで velocity は変わらない)
            bool adjusted = false;
            for (int y = 60; y < 400 && !adjusted; y += 4)
            {
                auto down = makeMouse(ed, { 200.0f, (float) y }, cmdShift);
                ed.mouseDown(down);
                auto drag = makeMouse(ed, { 200.0f, (float) y - 30.0f }, cmdShift);
                ed.mouseDrag(drag);
                ed.mouseUp(drag);
                for (const auto& n : readNotes(clip))
                    if (n.vel > 110) adjusted = true;
            }
            expect(adjusted, "Cmd+Shift drag on a note raises its velocity");
            // 和音のもう片方は元の値のまま (個別調整できる = 要望の本体)
            int changed = 0, unchanged = 0;
            for (const auto& n : readNotes(clip))
            {
                if (n.vel > 110) ++changed;
                else if (std::abs(n.vel - 100) <= 1) ++unchanged;
            }
            expect(changed == 1 && unchanged == 1,
                   "only the grabbed chord note changes velocity");
        }

        testNoteCommands();
        testEditsDuringDrag();
        testGroupMove();
    }

    // 複数ノートの移動は形を保ったまま端で止まる / クリックの手ぶれでは動かない /
    // Shift+ドラッグは選択に足す / 窓を閉じると試聴中の音が止まる
    void testGroupMove()
    {
        beginTest("note group moves keep their shape, clicks do not move notes, Shift-drag adds");
        const auto plain = juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier);
        const auto shift = juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::shiftModifier);
        const auto cmdA  = juce::KeyPress('A', juce::ModifierKeys(juce::ModifierKeys::commandModifier), 0);
        auto find = [](const MidiClip& c, int pitch) -> double
        { for (const auto& n : readNotes(c)) if (n.pitch == pitch) return n.start; return -1.0; };
        // x の位置でノートを掴める高さを探す (画面上の高さは表示位置しだいのため)
        auto findNoteY = [&](PianoRollEditor& ed, float x) -> float
        {
            for (int y = 60; y < 420; y += 4)
            {
                ed.mouseDown(makeMouse(ed, { x, (float) y }, plain));
                const int n = ed.getSelectedCountForTests();
                ed.mouseUp(makeMouse(ed, { x, (float) y }, plain));
                if (n == 1) return (float) y;
            }
            return -1.0f;
        };
        {
            MidiClip clip(0.0, 8.0);
            putNote(clip, 60, 0.25, 0.5);
            putNote(clip, 64, 1.03, 0.5);   // グリッドから外れた音
            PianoRollEditor ed(clip, 120.0);
            ed.setSize(900, 520);
            const float x = 48.0f + 1.2f * 200.0f;   // 2 つ目の音の上
            const float y = findNoteY(ed, x);
            expect(y > 0.0f, "setup: the note can be grabbed");
            ed.mouseDown(makeMouse(ed, { x, y }, plain));
            ed.mouseDrag(makeMouse(ed, { x + 1.0f, y }, plain));
            ed.mouseUp(makeMouse(ed, { x + 1.0f, y }, plain));
            expectWithinAbsoluteError(find(clip, 64), 1.03, 1e-3, "a shaky click does not snap the note");
            // 2 つ選んで大きく左へ: 先頭の音が 0 に着いた所で両方止まる
            ed.keyPressed(cmdA);
            ed.mouseDown(makeMouse(ed, { x, y }, plain));
            ed.mouseDrag(makeMouse(ed, { x - 190.0f, y }, plain));
            ed.mouseUp(makeMouse(ed, { x - 190.0f, y }, plain));
            expectWithinAbsoluteError(find(clip, 60), 0.0, 1e-3, "the first note stops at the clip start");
            expectWithinAbsoluteError(find(clip, 64), 0.78, 1e-3, "the other note keeps its distance");
        }
        {
            MidiClip clip(0.0, 8.0);
            putNote(clip, 120, 0.5, 0.5);
            putNote(clip, 113, 0.5, 0.5);
            PianoRollEditor ed(clip, 120.0);
            ed.setSize(900, 520);
            ed.keyPressed(cmdA);
            ed.keyPressed(juce::KeyPress(juce::KeyPress::upKey, juce::ModifierKeys(juce::ModifierKeys::shiftModifier), 0));
            expect(find(clip, 120) >= 0.0 && find(clip, 113) >= 0.0, "an octave that does not fit moves nothing");
        }
        {
            MidiClip clip(0.0, 8.0);
            putNote(clip, 60, 0.5, 0.5);
            putNote(clip, 60, 2.5, 0.5);
            PianoRollEditor ed(clip, 120.0);
            ed.setSize(900, 520);
            const float y = findNoteY(ed, 48.0f + 0.7f * 200.0f);
            expect(y > 0.0f, "setup: first note found");
            ed.mouseDown(makeMouse(ed, { 48.0f + 0.7f * 200.0f, y }, plain));
            ed.mouseUp(makeMouse(ed, { 48.0f + 0.7f * 200.0f, y }, plain));
            ed.mouseDown(makeMouse(ed, { 48.0f + 2.3f * 200.0f, y }, shift));
            ed.mouseDrag(makeMouse(ed, { 48.0f + 2.8f * 200.0f, y + 5.0f }, shift));
            ed.mouseUp(makeMouse(ed, { 48.0f + 2.8f * 200.0f, y + 5.0f }, shift));
            expectEquals(ed.getSelectedCountForTests(), 2, "Shift-drag keeps the notes already selected");
        }
        {
            MidiClip clip(0.0, 8.0);
            putNote(clip, 60, 0.5, 4.0);
            std::map<int, int> sounding;
            {
                PianoRollEditor ed(clip, 120.0);
                ed.setSize(900, 520);
                ed.onPreviewNote = [&sounding](int note, float, bool on) { sounding[note] += on ? 1 : -1; };
                expect(findNoteY(ed, 48.0f + 1.0f * 200.0f) > 0.0f, "setup: the note was clicked");
                expectEquals(sounding[60], 1, "setup: the clicked note sounds");
            }
            expectEquals(sounding[60], 0, "closing the editor stops the preview note");
        }
    }

    // ドラッグ中のキー/ステップ入力で選択やノートが変わっても、ドラッグが範囲外を読まない
    void testEditsDuringDrag()
    {
        beginTest("note drag: edit keys are ignored and selection changes stop the drag");
        const auto plain = juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier);
        const auto cmdA  = juce::KeyPress('A', juce::ModifierKeys(juce::ModifierKeys::commandModifier), 0);

        // (1) ドラッグ中の Cmd+A は無視され、掴んだノートだけが動く
        {
            MidiClip clip(0.0, 8.0);
            putNote(clip, 60, 0.5, 1.0);
            putNote(clip, 72, 5.0, 1.0);
            PianoRollEditor ed(clip, 120.0);
            ed.setSize(900, 520);
            bool grabbed = false;
            for (int y = 60; y < 400 && ! grabbed; y += 4)
            {
                ed.mouseDown(makeMouse(ed, { 200.0f, (float) y }, plain));
                if (ed.getSelectedCountForTests() == 1) grabbed = true;
                else ed.mouseUp(makeMouse(ed, { 200.0f, (float) y }, plain));
                if (grabbed)
                {
                    ed.keyPressed(cmdA);
                    expectEquals(ed.getSelectedCountForTests(), 1, "Cmd+A is ignored while dragging");
                    ed.mouseDrag(makeMouse(ed, { 260.0f, (float) y }, plain));
                    ed.mouseUp(makeMouse(ed, { 260.0f, (float) y }, plain));
                }
            }
            expect(grabbed, "a note can be grabbed");
            ed.keyPressed(cmdA);
            expectEquals(ed.getSelectedCountForTests(), 2, "Cmd+A works again after the drag");
            bool otherKept = false;
            for (const auto& n : readNotes(clip))
                if (n.pitch == 72 && std::abs(n.start - 5.0) < 1e-6) otherKept = true;
            expect(otherKept, "the note that was not grabbed stays put");
        }

        // (2) 2 つ選んでドラッグ中にステップ入力でノートが増え選択が変わっても落ちない (打ち切る)
        {
            MidiClip clip(0.0, 8.0);
            putNote(clip, 60, 0.5, 1.0);
            putNote(clip, 64, 0.5, 1.0);
            PianoRollEditor ed(clip, 120.0);
            ed.setSize(900, 520);
            ed.setStepModeForTests(true);
            bool grabbed = false;
            for (int y = 60; y < 400 && ! grabbed; y += 4)
            {
                ed.keyPressed(cmdA);
                ed.mouseDown(makeMouse(ed, { 200.0f, (float) y }, plain));
                if (ed.getSelectedCountForTests() == 2) grabbed = true;
                else { ed.mouseUp(makeMouse(ed, { 200.0f, (float) y }, plain)); continue; }
                ed.handleStepInputMidi(67, 0.8f, true);   // 選択が新しいノート 1 つに変わる
                ed.mouseDrag(makeMouse(ed, { 300.0f, (float) y - 40.0f }, plain));
                ed.mouseUp(makeMouse(ed, { 300.0f, (float) y - 40.0f }, plain));
                ed.handleStepInputMidi(67, 0.0f, false);
            }
            expect(grabbed, "two selected notes can be grabbed");
            expect(readNotes(clip).size() >= 3, "the step-input note was added and nothing crashed");
        }
    }

    // ── ノート編集コマンド (複製 / 終端クォンタイズ / 長さ揃え / 重なり解消 / オクターブ移動) ──
    static void putNote(MidiClip& clip, int pitch, double start, double dur,
                        juce::uint8 vel = 100)
    {
        auto on  = juce::MidiMessage::noteOn(1, pitch, vel);
        auto off = juce::MidiMessage::noteOff(1, pitch);
        on.setTimeStamp(start);
        off.setTimeStamp(start + dur);
        clip.getSequence().addEvent(on);
        clip.getSequence().addEvent(off);
        clip.getSequence().updateMatchedPairs();
    }

    struct FoundNote { double start; double dur; int pitch; int vel; };
    static std::vector<FoundNote> readNotes(const MidiClip& clip)
    {
        std::vector<FoundNote> out;
        const auto& seq = clip.getSequence();
        for (int i = 0; i < seq.getNumEvents(); ++i)
        {
            const auto& m = seq.getEventPointer(i)->message;
            if (!m.isNoteOn()) continue;
            const int offI = seq.getIndexOfMatchingKeyUp(i);
            const double offT = (offI >= 0) ? seq.getEventPointer(offI)->message.getTimeStamp()
                                            : m.getTimeStamp();
            out.push_back({ m.getTimeStamp(), offT - m.getTimeStamp(),
                            m.getNoteNumber(), (int) m.getVelocity() });
        }
        return out;
    }

    void testNoteCommands()
    {
        beginTest("note commands: duplicate / end-quantize / match lengths / overlaps / octave");

        const auto cmdA = juce::KeyPress('A', juce::ModifierKeys(juce::ModifierKeys::commandModifier), 0);

        // 複製 (Cmd+D): 選択スパン分だけ後ろへ。GRID 1/16 @120bpm = 0.125s 倍数へ切り上げ
        {
            MidiClip clip(0.0, 8.0);
            putNote(clip, 60, 0.0, 0.5);
            putNote(clip, 64, 1.0, 0.5);   // スパン = 1.5s (0.125 の倍数)
            PianoRollEditor ed(clip, 120.0);
            ed.setSize(900, 520);
            ed.keyPressed(cmdA);
            ed.duplicateSelected();
            auto ns = readNotes(clip);
            expect((int) ns.size() == 4, "duplicate doubles the note count");
            bool foundShifted = false;
            for (const auto& n : ns)
                if (n.pitch == 60 && std::abs(n.start - 1.5) < 1e-6) foundShifted = true;
            expect(foundShifted, "duplicate places copies one span later");
        }

        // 貼り付け (Cmd+V): 再生バーがクリップ内ならそこへ。末尾を越えたらクリップを延ばす
        // (旧実装は常に既存ノートの後ろへ置き、クリップ外の見えない・鳴らないノートになっていた)
        {
            const auto cmdC = juce::KeyPress('C', juce::ModifierKeys(juce::ModifierKeys::commandModifier), 0);
            const auto cmdV = juce::KeyPress('V', juce::ModifierKeys(juce::ModifierKeys::commandModifier), 0);
            MidiClip clip(0.0, 2.0);          // 1 小節 @120bpm
            putNote(clip, 60, 0.0, 0.5);
            putNote(clip, 64, 1.0, 1.0);      // 末尾 2.0 まで
            PianoRollEditor ed(clip, 120.0);
            ed.setSize(900, 520);
            ed.keyPressed(cmdA);
            ed.keyPressed(cmdC);
            ed.keyPressed(cmdV);              // 再生バー未設定 → 末尾 2.0 の後ろへ = クリップ外
            auto ns = readNotes(clip);
            expect((int) ns.size() == 4, "paste adds the copied notes");
            expect(clip.getDuration() >= 4.0 - 1e-6, "clip grows to the next bar so pasted notes stay inside");

            ed.setPlayheadPosition(0.5);      // クリップ内の再生バー位置へ
            ed.keyPressed(cmdV);
            ns = readNotes(clip);
            bool atPlayhead = false;
            for (const auto& n : ns)
                if (n.pitch == 60 && std::abs(n.start - 0.5) < 1e-6) atPlayhead = true;
            expect(atPlayhead, "paste goes to the playhead when it is inside the clip");
        }

        // 複製 (単一ノート・同一ピッチ隣接): 複製が元と同じ長さを保つ
        // (span == dur で複製の note-on が元の note-off と同時刻になるケース)
        {
            MidiClip clip(0.0, 8.0);
            putNote(clip, 65, 0.5, 0.75);   // 0.125 の倍数 → span = dur = 0.75
            PianoRollEditor ed(clip, 120.0);
            ed.setSize(900, 520);
            ed.keyPressed(cmdA);
            ed.duplicateSelected();
            auto ns = readNotes(clip);
            std::sort(ns.begin(), ns.end(),
                      [](const FoundNote& a, const FoundNote& b) { return a.start < b.start; });
            expect((int) ns.size() == 2, "adjacent duplicate keeps both notes");
            if (ns.size() == 2)
            {
                expect(std::abs(ns[1].start - 1.25) < 1e-6, "copy starts one span later");
                expect(std::abs(ns[1].dur - 0.75) < 1e-6, "copy keeps full duration");
                expect(std::abs(ns[0].dur - 0.75) < 1e-6, "original keeps full duration");
            }
        }

        // 複製 (クリップ末尾を越えるケース): 複製の長さを保ち、クリップを次の小節境界へ
        // 自動延長する (旧実装は末尾クランプで 0.01s の極小ノートになる不具合だった)
        {
            MidiClip clip(0.0, 2.0);          // 1 小節 @120bpm 4/4 = 2.0s
            putNote(clip, 65, 1.0, 0.75);     // 複製 [1.75, 2.5] は末尾 2.0 を越える
            PianoRollEditor ed(clip, 120.0);
            ed.setSize(900, 520);
            ed.keyPressed(cmdA);
            ed.duplicateSelected();
            auto ns = readNotes(clip);
            std::sort(ns.begin(), ns.end(),
                      [](const FoundNote& a, const FoundNote& b) { return a.start < b.start; });
            expect((int) ns.size() == 2, "over-end duplicate keeps both notes");
            if (ns.size() == 2)
                expect(std::abs(ns[1].dur - 0.75) < 1e-6,
                       "over-end duplicate keeps full duration (no clamp)");
            expect(std::abs(clip.getDuration() - 4.0) < 1e-9,
                   "clip auto-extends to next bar boundary (2.0 -> 4.0)");
        }

        // 右端を縮めて隠したノートは、複製でクリップが延びても復活しない
        {
            MidiClip clip(0.0, 2.0);
            putNote(clip, 65, 1.0, 0.75);
            putNote(clip, 40, 2.5, 0.5);      // 隠れている (延びた範囲 2..4 に入る)
            putNote(clip, 41, 5.0, 0.5);      // 延びた後も隠れたまま
            PianoRollEditor ed(clip, 120.0);
            ed.setSize(900, 520);
            ed.keyPressed(cmdA);
            ed.duplicateSelected();
            std::vector<juce::MidiMessage> playable;
            clip.appendPlayableEvents(playable, 0.0);
            int ons = 0, oldOnes = 0;
            for (auto& m : playable)
                if (m.isNoteOn()) { ++ons; if (m.getNoteNumber() < 60) ++oldOnes; }
            expectEquals(ons, 2, "only the note and its copy sound");
            expectEquals(oldOnes, 0, "the trimmed-off note does not come back");
            expectEquals((int) readNotes(clip).size(), 3, "the note further right is still kept hidden");
        }

        // レーンの範囲選択を残したままノートを選んで Delete → 消えるのはノート
        {
            MidiClip clip(0.0, 8.0);
            putNote(clip, 65, 1.0, 0.75);
            auto pb = juce::MidiMessage::pitchWheel(1, 12000);
            pb.setTimeStamp(2.0);
            clip.getSequence().addEvent(pb);
            PianoRollEditor ed(clip, 120.0);
            ed.setSize(900, 520);
            ed.setCtrlLaneForTests(1);
            const auto left = juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier);
            auto a = makeMouse(ed, { 60.0f, 470.0f }, left);
            auto b = makeMouse(ed, { 880.0f, 470.0f }, left);
            ed.mouseDown(a); ed.mouseDrag(b); ed.mouseUp(b);
            expect(ed.hasCtrlSelectionForTests(), "lane range selected");
            ed.keyPressed(cmdA);
            ed.keyPressed(juce::KeyPress(juce::KeyPress::deleteKey));
            expectEquals((int) readNotes(clip).size(), 0, "the notes are deleted");
            expectEquals(countPitchWheelEvents(clip), 1, "the pitch bend stays");
        }

        // 複製の自動延長はタイムラインの小節境界に合わせる (3/4 @120bpm = 1.5s/小節。
        // 旧実装は 4/4 固定で数え、3/4 の曲では小節の途中で止まっていた)
        {
            MidiClip clip(0.0, 1.5);
            putNote(clip, 65, 1.0, 0.75);     // 複製 [1.75, 2.5] は末尾 1.5 を越える
            PianoRollEditor ed(clip, 120.0);
            AppSettings threeFour;
            threeFour.meterNumerator = 3;
            ed.setTiming(threeFour);
            ed.setSize(900, 520);
            ed.keyPressed(cmdA);
            ed.duplicateSelected();
            expect(std::abs(clip.getDuration() - 3.0) < 1e-9,
                   "clip auto-extends to the timeline's bar boundary (3/4: 1.5 -> 3.0)");
        }

        // 後ろに別の MIDI クリップがあれば、その頭までしか延ばさない (重なると両方鳴るため)。
        // はみ出したノートは短くし、頭より後ろから始まるノートは置かない
        {
            MidiClip clip(0.0, 2.0);
            putNote(clip, 65, 1.0, 0.75);     // 複製 [1.75, 2.5]
            putNote(clip, 67, 1.6, 0.2);      // 複製 [2.35, 2.55] (span は 1.0..1.8 → GRID 無しで 0.8)
            PianoRollEditor ed(clip, 120.0);
            ed.nextClipStartAbs = [] { return 2.25; };
            ed.setSize(900, 520);
            ed.keyPressed(cmdA);
            ed.duplicateSelected();
            expect(std::abs(clip.getDuration() - 2.25) < 1e-9, "extension stops at the next clip's start");
            auto ns = readNotes(clip);
            bool allInside = true;
            for (auto& n : ns) if (n.start + n.dur > 2.25 + 1e-6) allInside = false;
            expect(allInside, "no note sticks out past the capped clip end");
        }

        // 複製 (実アプリ経路 = 外部 UndoManager + callAsync コミット + reload):
        // コミットが発火しても複製の長さが保たれ、選択も消えないこと
        {
            MidiClip clip(0.0, 2.0);          // 1 小節 → 複製で自動延長されるケース
            putNote(clip, 65, 1.0, 0.75);
            PianoRollEditor ed(clip, 120.0);
            ed.setSize(900, 520);
            juce::UndoManager um;
            ed.setUndoManager(&um);
            juce::Component::SafePointer<PianoRollEditor> safeEd(&ed);
            ed.setExternalReloadCallback([safeEd](MidiClip*)
            {
                if (auto* p = safeEd.getComponent()) p->reloadNotesFromClip();
            });
            ed.keyPressed(cmdA);
            ed.duplicateSelected();
            // callAsync のコミットを発火させる (実アプリのメッセージループ相当)
            juce::MessageManager::getInstance()->runDispatchLoopUntil(80);
            auto ns = readNotes(clip);
            std::sort(ns.begin(), ns.end(),
                      [](const FoundNote& a, const FoundNote& b) { return a.start < b.start; });
            expect((int) ns.size() == 2, "async commit keeps both notes");
            if (ns.size() == 2)
                expect(std::abs(ns[1].dur - 0.75) < 1e-6, "async commit keeps copy duration");
            expect(ed.getSelectedCountForTests() > 0, "selection survives async commit");
            // Undo でノートもクリップ延長も元へ戻る
            um.undo();
            expect((int) readNotes(clip).size() == 1, "undo removes the duplicate");
            expect(std::abs(clip.getDuration() - 2.0) < 1e-9,
                   "undo restores original clip duration");
            um.redo();
            expect((int) readNotes(clip).size() == 2, "redo restores the duplicate");
            expect(std::abs(clip.getDuration() - 4.0) < 1e-9,
                   "redo restores extended clip duration");
        }

        // ナッジ (実アプリ経路): ↑ 移動後もコミットを跨いで選択が残り、連続 Shift+↑ が効く
        {
            MidiClip clip(0.0, 8.0);
            putNote(clip, 60, 0.0, 0.5);
            PianoRollEditor ed(clip, 120.0);
            ed.setSize(900, 520);
            juce::UndoManager um;
            ed.setUndoManager(&um);
            juce::Component::SafePointer<PianoRollEditor> safeEd(&ed);
            ed.setExternalReloadCallback([safeEd](MidiClip*)
            {
                if (auto* p = safeEd.getComponent()) p->reloadNotesFromClip();
            });
            ed.keyPressed(cmdA);
            const auto shiftUp = juce::KeyPress(juce::KeyPress::upKey,
                                                juce::ModifierKeys(juce::ModifierKeys::shiftModifier), 0);
            ed.keyPressed(shiftUp);
            juce::MessageManager::getInstance()->runDispatchLoopUntil(80);
            expect(ed.getSelectedCountForTests() > 0, "selection survives commit after nudge");
            ed.keyPressed(shiftUp);   // 2 オクターブ目 (選択が残っていれば効く)
            juce::MessageManager::getInstance()->runDispatchLoopUntil(80);
            auto ns = readNotes(clip);
            expect((int) ns.size() == 1 && ns[0].pitch == 84,
                   "second Shift+Up still applies (two octaves total)");
        }

        // 終端クォンタイズ: end 0.13 → 0.125 / 極小は次のグリッド線まで確保
        {
            MidiClip clip(0.0, 8.0);
            putNote(clip, 60, 0.0, 0.13);
            PianoRollEditor ed(clip, 120.0);   // 既定 GRID 1/16 = 0.125s
            ed.setSize(900, 520);
            ed.keyPressed(cmdA);
            ed.quantizeNoteEnds();
            auto ns = readNotes(clip);
            expect((int) ns.size() == 1 && std::abs(ns[0].dur - 0.125) < 1e-6,
                   "note end snapped to grid (0.13 -> 0.125)");
        }

        // 長さを揃える: 最も早いノートの長さへ統一
        {
            MidiClip clip(0.0, 8.0);
            putNote(clip, 60, 0.0, 0.5);
            putNote(clip, 62, 1.0, 0.2);
            PianoRollEditor ed(clip, 120.0);
            ed.setSize(900, 520);
            ed.keyPressed(cmdA);
            ed.equalizeLengths();
            auto ns = readNotes(clip);
            bool allHalf = !ns.empty();
            for (const auto& n : ns) allHalf = allHalf && std::abs(n.dur - 0.5) < 1e-6;
            expect(allHalf, "lengths matched to earliest note (0.5)");
        }

        // 重なり解消: コマンド実行後は同一ピッチのノートが重ならない (契約)。
        // 注: JUCE の updateMatchedPairs が書き込み時点で同一ピッチの重なりを切り詰めるため、
        // クリップ経由の重なりは読み込みで既に正規化されうる。resolveOverlaps の削除/トリム
        // 分岐はエディタ内で作った未書き出し状態も対象で、ここでは最終状態の不変条件
        // 「重なりゼロ + ノートが失われない (全域はカバーされたまま)」を固定する
        {
            MidiClip clip(0.0, 8.0);
            putNote(clip, 60, 0.0, 1.0);
            putNote(clip, 60, 0.5, 1.0);   // 元の全域 = [0, 1.5]
            PianoRollEditor ed(clip, 120.0);
            ed.setSize(900, 520);
            ed.resolveOverlaps();          // 無選択 = 全ノート対象
            auto ns = readNotes(clip);
            std::sort(ns.begin(), ns.end(),
                      [](const FoundNote& a, const FoundNote& b) { return a.start < b.start; });
            expect(! ns.empty(), "notes remain after overlap resolve");
            bool noOverlap = true;
            for (size_t i = 0; i + 1 < ns.size(); ++i)
                if (ns[i].pitch == ns[i + 1].pitch
                    && ns[i].start + ns[i].dur > ns[i + 1].start + 1e-6)
                    noOverlap = false;
            expect(noOverlap, "no same-pitch overlap remains");
            expect(std::abs(ns.front().start - 0.0) < 1e-6, "coverage starts at 0");
        }

        // Shift+↑/↓: オクターブ移動
        {
            MidiClip clip(0.0, 8.0);
            putNote(clip, 60, 0.0, 0.5);
            PianoRollEditor ed(clip, 120.0);
            ed.setSize(900, 520);
            ed.keyPressed(cmdA);
            ed.keyPressed(juce::KeyPress(juce::KeyPress::upKey,
                                         juce::ModifierKeys(juce::ModifierKeys::shiftModifier), 0));
            auto ns = readNotes(clip);
            expect((int) ns.size() == 1 && ns[0].pitch == 72, "Shift+Up moves one octave up");
            ed.keyPressed(juce::KeyPress(juce::KeyPress::downKey,
                                         juce::ModifierKeys(juce::ModifierKeys::shiftModifier), 0));
            ns = readNotes(clip);
            expect((int) ns.size() == 1 && ns[0].pitch == 60, "Shift+Down moves back down");
        }
    }
};

static PianoRollLaneTests pianoRollLaneTests;

} // namespace
