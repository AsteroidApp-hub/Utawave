// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — タイムラインのドラッグ操作のユニットテスト
//
// 本物の TimelineView を画面に載せずに作り、合成 MouseEvent で mouseDown/Drag/Up を直接動かす。
//   ・クリックの手ぶれ (1〜2px) ではクリップの位置・長さ・フェード・重なりの前後が変わらない
//   ・複数選択を別トラックへ動かすと全員が移り、Undo 1 回で全員が元へ戻る
//   ・クロスフェードした 2 つを一緒に動かしても、互いに切られない
//   ・クロスフェードの中央/左端を動かしても、右クリップの音量カーブは音に対して動かない
// 尺は 120 BPM・1 拍 100px = 1 秒 200px。ダミー File (デコードしない)。expect は ASCII。

#include <JuceHeader.h>
#include "../Source/UI/TimelineView.h"
#include "../Source/Audio/KeyChange.h"
#include "../Source/UI/TrackSelection.h"
#include "../Source/UI/GridSnapMath.h"
#include "../Source/Tracks/TrackManager.h"
#include "../Source/Tracks/MidiClip.h"
#include "../Source/Audio/builtin/BuiltInEQ.h"

namespace
{

class TimelineDragTests : public juce::UnitTest
{
public:
    TimelineDragTests() : juce::UnitTest("Timeline drags") {}

    struct Scene
    {
        juce::AudioFormatManager fmt;
        TrackManager             tm { fmt };
        juce::UndoManager        undo;
        TimelineView             tv { tm };
        juce::Component&         comp { tv };   // マウス操作は Component として呼ぶ

        explicit Scene(int numTracks)
        {
            fmt.registerBasicFormats();
            for (int i = 0; i < numTracks; ++i) tm.addTrack("T" + juce::String(i + 1));
            AppSettings s;
            s.snapMode = SnapMode::Quarter;   // 0.5 秒
            s.playheadFollowsSelection = false;
            tv.setAppSettings(s);
            tv.setBpm(120.0);
            tv.setSize(1600, 900);
            tv.setHorizontalZoom(100.0);
            tv.setUndoManager(&undo);
            tv.setEditChangeCallback([] {});
            tv.refresh();
        }
        AudioClip* add(int track, double start, double dur, double offset = 0.0)
        {
            auto* c = tm.getTrack(track)->addClipToLane0(
                juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("utawave_drag_dummy.wav"), start, dur);
            c->setFileOffset(offset);
            return c;
        }
        std::vector<std::unique_ptr<AudioClip>>& clips(int track) { return tm.getTrack(track)->getLane(0)->clips; }
        float x(double sec) const { return (float) (sec * 200.0); }
        // トラックのクリップ下半分 (移動として掴める高さ)
        float y(int track)
        {
            return (float) (tv.getScene().layout.area().getY() + tm.getTrackY(track)
                            + tm.getTrack(track)->getMainHeight() * 7 / 10);
        }
        juce::MouseEvent ev(juce::Point<float> p, int extraMods = 0)
        {
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), p,
                                    juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier | extraMods),
                                    0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &tv, &tv, juce::Time::getCurrentTime(), p,
                                    juce::Time::getCurrentTime(), 1, false);
        }
        void drag(juce::Point<float> from, juce::Point<float> to)
        {
            comp.mouseDown(ev(from));
            comp.mouseDrag(ev(to));
            comp.mouseUp(ev(to));
        }
        void shiftClick(juce::Point<float> p)
        {
            comp.mouseDown(ev(p, juce::ModifierKeys::shiftModifier));
            comp.mouseUp(ev(p, juce::ModifierKeys::shiftModifier));
        }
        AudioClip* at(int track, double start)
        {
            for (auto& c : clips(track))
                if (std::abs(c->getStartPosition() - start) < 1.0e-6) return c.get();
            return nullptr;
        }
    };

    void runTest() override
    {
        testShakyClick();
        testGroupToOtherTrack();
        testGrabAnyOfTheGroup();
        testGroupKeepsCrossfade();
        testCrossfadeDragKeepsEnvelope();
        testBarLinesFollowTheBeat();
        testTempoFlagSnapsToTheOldBeat();
        testRulerClicks();
        testRulerAddClicks();
        testPitchFileNames();
        testDoubleClickMakesBarClip();
        testPrimaryAfterClick();
        testClosedFolderIsNotHit();
        testHiddenRowsAreNotEdited();
        testMissingTakeRow();
        testGainPointKeepsLevel();
        testTempoChangeMovesRulerPlayhead();
        testEqNodeClick();
    }

    // 範囲を選んだ後にフォルダを閉じた・閉じたフォルダに MIDI がある時、見えない所や関係のない行を消さない
    void testHiddenRowsAreNotEdited()
    {
        beginTest("closed folder: range delete, copy and select-all leave hidden and other rows alone");
        Scene s(4);
        s.tm.getTrack(0)->setFolderTrack(true);
        for (int i : { 1, 2 }) s.tm.getTrack(i)->setFolderParent(s.tm.getTrack(0));
        s.tm.getTrack(2)->setMidiTrack(true);
        s.tm.getTrack(2)->addMidiClip(1.0, 2.0);
        s.add(1, 1.0, 2.0);
        s.add(3, 1.0, 2.0);
        s.tv.refresh();
        s.tv.setSelectionFocus(1, 0);
        s.tv.setSelectionRange(0.5, 3.5, true);
        s.tm.getTrack(0)->setFolderOpen(false);
        s.tv.refresh();

        s.tv.copySelectedClips();
        s.tv.setPlayheadPosition(20.0);
        s.tv.pasteAtPlayhead();
        expectEquals((int) (s.clips(0).size() + s.clips(1).size() + s.clips(2).size() + s.clips(3).size()), 2, "nothing visible to copy");
        expectEquals(s.tm.getTrack(2)->getMidiClipCount(), 1);
        s.tv.deleteSelectionRange();
        expectEquals((int) s.clips(1).size(), 1, "hidden clip stays");
        expectEquals((int) s.clips(3).size(), 1, "clip in another track stays");
        expectEquals(s.tm.getTrack(2)->getMidiClipCount(), 1, "hidden MIDI clip stays");

        s.tv.setSelectionRange(0.0, 0.0, false);
        s.tv.selectAllClips();
        s.tv.deleteSelectedAudioAndMidi();
        expectEquals((int) s.clips(3).size(), 0, "visible clip deleted");
        expectEquals((int) s.clips(1).size(), 1, "hidden clip was not selected");
        expectEquals(s.tm.getTrack(2)->getMidiClipCount(), 1, "hidden MIDI clip was not selected");
        s.undo.undo();
        expectEquals((int) s.clips(3).size(), 1, "undo");
    }

    // 選んでいたテイクの行が、元に戻すなどで無くなった後に操作しても落ちない
    void testMissingTakeRow()
    {
        beginTest("focus on a take row that no longer exists");
        Scene s(1);
        s.add(0, 1.0, 2.0);
        s.tv.setSelectionFocus(0, 5);
        s.tv.setSelectionRange(1.5, 2.0, true);
        expect(! s.tv.toggleFocusLaneSolo(), "no take to solo");
        expect(! s.tv.copySelectionRangeToRecLane(), "no take to use");
        s.tv.copySelectedClips();
        expect(s.tm.getTrack(0)->getLane(5) == nullptr && s.tm.getTrack(0)->getLane(-1) == nullptr, "missing rows are null");
    }

    // 閉じたフォルダの中 (見えない行) のクリップは、下のトラックの位置で掴めたり選ばれたりしない
    void testClosedFolderIsNotHit()
    {
        beginTest("clips inside a closed folder are never hit through the track below");
        auto build = [this] (Scene& s, bool midiChild)
        {
            auto* folder = s.tm.getTrack(0);
            auto* child  = s.tm.getTrack(1);
            folder->setFolderTrack(true);
            child->setFolderParent(folder);
            if (midiChild) { child->setMidiTrack(true); child->addMidiClip(1.0, 2.0); }
            else             s.add(1, 1.0, 2.0);
            folder->setFolderOpen(false);
            s.tv.refresh();
            expectEquals(child->getTotalHeight(), 0, "the child row is hidden");
        };
        {
            Scene s(3);
            build(s, true);
            s.add(2, 1.0, 2.0);
            s.drag({ s.x(2.0), s.y(2) }, { s.x(4.0), s.y(2) });
            expect(s.at(2, 3.0) != nullptr, "the visible audio clip is the one that moves");
            expectWithinAbsoluteError(s.tm.getTrack(1)->getMidiClip(0)->getStartPosition(), 1.0, 1.0e-6,
                                      "the hidden MIDI clip stays");
        }
        {
            Scene s(3);
            build(s, true);
            s.comp.mouseDoubleClick(s.ev({ s.x(6.2), s.y(2) }));
            expectEquals(s.tm.getTrack(1)->getMidiClipCount(), 1, "no new clip in the hidden MIDI track");
        }
        {
            Scene s(3);
            build(s, false);
            AppSettings as;
            as.toolMode = ToolMode::Click;      // 何もない所からのドラッグ = 囲んで選ぶ
            s.tv.setAppSettings(as);
            s.add(2, 1.0, 2.0);
            // フォルダの行から下のトラックまでを囲む (間に見えない行がある)
            s.drag({ s.x(0.5), s.y(0) }, { s.x(4.0), s.y(2) });
            s.tv.deleteSelectedClips();
            expectEquals((int) s.clips(2).size(), 0, "the visible clip was selected and deleted");
            expectEquals((int) s.clips(1).size(), 1, "the hidden clip was not selected");
        }
    }

    // 音量を下げたクリップの線にポイントを足しても音量は変わらない。ドラッグした高さ = 聞こえる音量
    void testGainPointKeepsLevel()
    {
        beginTest("adding a volume point does not change the level; dragging sets the level under the mouse");
        Scene s(1);
        AppSettings as;
        as.showClipGain = true;
        as.playheadFollowsSelection = false;
        s.tv.setAppSettings(as);
        auto* c = s.add(0, 0.0, 4.0);
        const float gain = juce::Decibels::decibelsToGain(-20.0f);
        c->setGain(gain);
        auto level = [&](double t) { return juce::Decibels::gainToDecibels(c->getGain()) + c->getEnvelopeDBAt(t); };

        const int   mainH = s.tm.getTrack(0)->getMainHeight();
        const float top   = s.y(0) - (float) (mainH * 7 / 10);
        const float midY  = top + (float) mainH * 0.5f;
        s.comp.mouseDown(s.ev({ s.x(2.0), midY }));
        s.comp.mouseUp(s.ev({ s.x(2.0), midY }));
        expectEquals((int) c->getGainPoints().size(), 1, "point added");
        expectWithinAbsoluteError(level(2.0), -20.0f, 0.01f, "level unchanged");
        if (c->getGainPoints().size() != 1) return;

        // 線の上 (-20 dB の高さ) にあるポイントを掴んで中央 (0 dB) へ
        const float yAt20 = midY + (float) ((mainH - 4) / 2) * 20.0f / 60.0f;
        s.drag({ s.x(2.0), yAt20 }, { s.x(2.0), midY });
        expectEquals((int) c->getGainPoints().size(), 1, "grabbed, not added");
        expectWithinAbsoluteError(level(2.0), 0.0f, 2.0f, "level follows the mouse");
        s.undo.undo();
        expectWithinAbsoluteError(level(2.0), -20.0f, 0.01f, "undo restores the level");
        s.undo.undo();
        expect(c->getGainPoints().empty(), "undo removes the point");
        expectWithinAbsoluteError(c->getGain(), gain, 1.0e-6f, "clip gain untouched");
    }

    // 内蔵 EQ のノードの端をクリックしただけでは値が動かない
    // 停止中にテンポを変えると、下の再生バーだけ動いてルーラー側の線が古い位置に残っていた
    void testTempoChangeMovesRulerPlayhead()
    {
        beginTest("changing the tempo or zoom while stopped moves the playhead in the ruler too");
        Scene s(1);
        s.tv.setPlayheadPosition(4.0);
        expectWithinAbsoluteError(s.tv.getRuler().getPlayheadX(), 800.0, 0.01);
        s.tv.setBpm(60.0);
        expectWithinAbsoluteError(s.tv.getRuler().getPlayheadX(), 400.0, 0.01);
        s.tv.setHorizontalZoom(50.0);
        expectWithinAbsoluteError(s.tv.getRuler().getPlayheadX(), 200.0, 0.01);
        s.tv.setBpm(120.0);
        expectWithinAbsoluteError(s.tv.getRuler().getPlayheadX(), 400.0, 0.01);
    }

    void testEqNodeClick()
    {
        beginTest("clicking an EQ node without moving does not change the EQ");
        BuiltInEQ eq;
        eq.prepareToPlay(48000.0, 512);
        std::unique_ptr<juce::AudioProcessorEditor> ed(eq.createEditor());
        juce::Component& comp = *ed;
        const float before = eq.getP(BuiltInEQ::MidHz);
        // MidHz のノード中心 (ゲイン 0 dB = グラフの縦中央) から 5px ずらして掴む
        const juce::Rectangle<int> graph = ed->getLocalBounds().withTrimmedTop(62).withTrimmedBottom(136).reduced(18 + 16, 12);
        const float cx = (float) (graph.getX() + std::log(before / 20.0) / std::log(1000.0) * graph.getWidth());
        const juce::Point<float> down { cx + 5.0f, (float) graph.getCentreY() + 5.0f };
        auto ev = [&](juce::Point<float> p)
        {
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), p,
                                    juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier),
                                    0.0f, 0.0f, 0.0f, 0.0f, 0.0f, ed.get(), ed.get(), juce::Time::getCurrentTime(), down,
                                    juce::Time::getCurrentTime(), 1, false);
        };
        const juce::Point<float> p = down;
        comp.mouseDown(ev(p));
        comp.mouseDrag(ev(p));
        expectWithinAbsoluteError(eq.getP(BuiltInEQ::MidHz), before, before * 0.001f, "frequency unchanged");
        expectWithinAbsoluteError(eq.getP(BuiltInEQ::MidDb), 0.0f, 0.01f, "gain unchanged");
        comp.mouseDrag(ev(p.translated(0.0f, -60.0f)));
        expect(eq.getP(BuiltInEQ::MidDb) > 3.0f, "dragging still works");
        comp.mouseUp(ev(p));
    }

    // Cmd+クリックで選択を外した後、ショートカットの対象 (主選択) が選択中のトラックになる
    void testPrimaryAfterClick()
    {
        beginTest("deselecting a track moves the main selection to a track that is still selected");
        using TrackSelection::primaryAfterClick;
        expectEquals(primaryAfterClick({ 1, 3 }, 3), 3, "still selected: the clicked one");
        expectEquals(primaryAfterClick({ 1, 5 }, 4), 5, "nearest below");
        expectEquals(primaryAfterClick({ 1, 5 }, 2), 1, "nearest above");
        expectEquals(primaryAfterClick({ 1 }, 7), 1, "only one left (above)");
        expectEquals(primaryAfterClick({ 6 }, 2), 6, "only one left (below)");
        expectEquals(primaryAfterClick({}, 2), -1, "nothing selected");
    }

    // MIDI トラックの空きをダブルクリック → ルーラーの小節に合わせたクリップができる
    void testDoubleClickMakesBarClip()
    {
        beginTest("double-clicking an empty bar makes a clip that fits that bar");
        Scene s(1);
        auto* t = s.tm.getTrack(0);
        t->setMidiTrack(true);
        AppSettings as;
        as.snapMode = SnapMode::Quarter;
        as.meterChanges = { { 2, 3, 4 } };   // 3 小節目から 3/4 (120 BPM: 4.0 秒から 1.5 秒ずつ)
        s.tv.setAppSettings(as);
        s.tv.refresh();

        s.comp.mouseDoubleClick(s.ev({ s.x(5.8), s.y(0) }));
        expectEquals(t->getMidiClipCount(), 1, "one clip made");
        if (t->getMidiClipCount() != 1) return;
        expectWithinAbsoluteError(t->getMidiClip(0)->getStartPosition(), 5.5, 1.0e-6, "starts at bar 4");
        expectWithinAbsoluteError(t->getMidiClip(0)->getDuration(), 1.5, 1.0e-6, "one 3/4 bar long");

        // 同じ小節の途中まで既存クリップがある時は、空いている部分だけに作る
        t->addMidiClip(1.0, 0.5);
        s.comp.mouseDoubleClick(s.ev({ s.x(1.8), s.y(0) }));
        expectEquals(t->getMidiClipCount(), 3, "clip made in the gap");
        const MidiClip* made = nullptr;
        for (int i = 0; i < t->getMidiClipCount(); ++i)
            if (std::abs(t->getMidiClip(i)->getStartPosition() - 1.5) < 1.0e-6) made = t->getMidiClip(i);
        expect(made != nullptr && std::abs(made->getDuration() - 0.5) < 1.0e-6, "fills only the free part");
        s.undo.undo();
        expectEquals(t->getMidiClipCount(), 2, "undone");
    }

    // キー変更済みファイルの名前から元ファイルを探す
    void testPitchFileNames()
    {
        beginTest("only names made by the key change are resolved to their original");
        const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("UtawavePitchNames");
        dir.deleteRecursively();
        dir.createDirectory();
        for (auto* n : { "my.wav", "my_pitch_song.wav", "my_pitch2.wav", "my_pitch-3.wav", "lost_pitch+2.wav" })
            dir.getChildFile(n).replaceWithText("x");
        auto resolve = [&dir](const char* n, int& st)
        {
            const auto origin = KeyChange::originOf(dir.getChildFile(n));
            st = origin.semitones;
            return origin.file.getFileName();
        };
        int st = 0;
        expectEquals(resolve("my_pitch-3.wav", st), juce::String("my.wav"));
        expectEquals(st, -3);
        expectEquals(KeyChange::fileFor(dir.getChildFile("my.wav"), -3).getFileName(), juce::String("my_pitch-3.wav"), "and back");
        expectEquals(resolve("my_pitch_song.wav", st), juce::String("my_pitch_song.wav"), "user's own name is kept");
        expectEquals(st, 0);
        expectEquals(resolve("my_pitch2.wav", st), juce::String("my_pitch2.wav"), "no sign = not ours");
        expectEquals(resolve("lost_pitch+2.wav", st), juce::String("lost_pitch+2.wav"), "original is gone");
        expectEquals(st, 0);
        dir.deleteRecursively();
    }

    // 小節線・グリッドの位置は、クリックやプラグインへ渡す拍の数え方 (AppSettings::beatsAtTime) と
    // 同じ。テンポが拍の途中で変わる曲 (GRID Off で足した・後から曲頭のテンポを変えた・MIDI を
    // 取り込んだ) で、変わった後の小節線がずれ続けていた
    void testBarLinesFollowTheBeat()
    {
        beginTest("bar lines and grid agree with the beats that are heard, for random tempo/meter maps");
        juce::Random rng(20261223);
        int wrongLine = 0, wrongBar = 0, wrongName = 0, wrongSnap = 0, wrongRoll = 0;
        for (int song = 0; song < 200; ++song)
        {
            AppSettings s;
            s.initialBpm     = 40.0 + rng.nextInt(20000) / 100.0;
            s.meterNumerator = 1 + rng.nextInt(9);
            double at = 0.0;
            for (int i = rng.nextInt(6); --i >= 0;)
            {
                at += 0.2 + rng.nextDouble() * 9.0;   // 拍には合わせない
                s.bpmChanges.push_back({ at, 40.0 + rng.nextInt(20000) / 100.0 });
            }
            int barIdx = 0;
            for (int i = rng.nextInt(4); --i >= 0;)
            {
                barIdx += 1 + rng.nextInt(6);
                s.meterChanges.push_back({ barIdx, 1 + rng.nextInt(9), 4 });
            }
            TimelineRuler r;
            r.setBpm(s.initialBpm);
            r.setMeter(s.meterNumerator, s.meterDenominator);
            r.setBpmChanges(s.bpmChanges);
            r.setMeterChanges(s.meterChanges);

            double beats = 0.0;
            for (int bar = 1; bar <= 40; ++bar)
            {
                const double t = r.barStartSecs(bar);
                if (std::abs(s.beatsAtTime(t) - beats) > 1.0e-6) ++wrongLine;
                if (r.barAtTime(t) != bar) ++wrongBar;
                int gotBar = 0, gotBeat = 0;
                s.barAndBeatAtTime(t, gotBar, gotBeat);
                if (gotBar != bar || gotBeat != 1) ++wrongName;
                // 1/8 の吸着先も拍の数え方と同じ (0.5 拍の倍数)
                const double g = GridSnapMath::snapToGrid(t + rng.nextDouble() * 0.7, SnapMode::Eighth, s.initialBpm,
                                                          s.bpmChanges, s.meterNumerator, s.meterChanges);
                const double half = s.beatsAtTime(g) * 2.0;
                if (std::abs(half - std::round(half)) > 1.0e-6) ++wrongSnap;
                int num = 4, den = 4;
                s.getMeterAtBar(bar, num, den);
                beats += num;
            }

            // ピアノロールが描く線: 小節頭はルーラーと同じ番号・同じ時刻、順番どおり、吸着先は動かない
            const SnapMode modes[] { SnapMode::Off, SnapMode::Bar, SnapMode::Half, SnapMode::Quarter, SnapMode::Sixteenth, SnapMode::QuarterT };
            const auto mode = modes[song % 6];
            double last = -1.0;
            int    bars = 0;
            GridSnapMath::forEachLine(0.0, mode, s, [&](double t, GridSnapMath::Line kind, bool onGrid, int bar)
            {
                if (t <= last) ++wrongRoll;
                last = t;
                if (kind == GridSnapMath::Line::Bar && (++bars != bar || std::abs(t - r.barStartSecs(bar)) > 1.0e-9)) ++wrongRoll;
                const double b = s.beatsAtTime(t);
                if (kind == GridSnapMath::Line::Beat && std::abs(b - std::round(b)) > 1.0e-6) ++wrongRoll;
                const double snapped = GridSnapMath::snapToGrid(t, mode, s.initialBpm, s.bpmChanges, s.meterNumerator, s.meterChanges);
                if (onGrid && std::abs(snapped - t) > 1.0e-7) ++wrongRoll;
                if (! onGrid && mode != SnapMode::Off && std::abs(snapped - t) < 1.0e-4) ++wrongRoll;
                return bar < 20;
            });
            if (bars != 20) ++wrongRoll;
        }
        expectEquals(wrongLine, 0, "bar lines off the beat");
        expectEquals(wrongBar,  0, "bar number at a bar line");
        expectEquals(wrongName, 0, "position display at a bar line");
        expectEquals(wrongSnap, 0, "grid lines off the beat");
        expectEquals(wrongRoll, 0, "piano roll lines");
    }

    // テンポの旗を動かす時は、動かしている旗を除いた拍に吸着する (自分自身のテンポで吸着先が変わらない)
    void testTempoFlagSnapsToTheOldBeat()
    {
        beginTest("dragging a tempo flag snaps to the beats before it");
        TimelineRuler r;
        juce::Component& rc = r;
        r.setSize(1200, 80);
        r.setBpm(120.0);
        r.setPixelsPerBeat(50.0);   // 1 秒 = 100px
        r.setBpmChanges({ { 2.0, 90.0 } });
        std::vector<BpmChange> last;
        r.onBpmChangesUpdated = [&](const std::vector<BpmChange>& l) { last = l; };
        r.onSnapTimeForBpm = [&](double t, const std::vector<BpmChange>& others)
        { return GridSnapMath::snapToGrid(t, SnapMode::Quarter, 120.0, others, 4, {}); };
        auto ev = [&rc](float x, float y)
        {
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), { x, y },
                                    juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier),
                                    0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &rc, &rc, juce::Time::getCurrentTime(), { x, y },
                                    juce::Time::getCurrentTime(), 1, false);
        };
        rc.mouseDown(ev(203.0f, 22.0f));
        rc.mouseDrag(ev(395.0f, 22.0f));   // 3.95 秒 → 120 の拍で 4.0 秒 (90 の拍なら 4.0 にならない)
        rc.mouseUp(ev(395.0f, 22.0f));
        expect(last.size() == 1, "still one flag");
        if (last.size() == 1) expectWithinAbsoluteError(last[0].timeSec, 4.0, 1.0e-9);
    }

    // ルーラーのテンポ/拍子の旗・ルーラー範囲の端は、クリックの手ぶれでは動かない
    void testRulerClicks()
    {
        beginTest("ruler flags and range ends do not move on a shaky click");
        TimelineRuler r;
        juce::Component& rc = r;
        r.setSize(1200, 80);
        r.setBpm(120.0);
        r.setPixelsPerBeat(4.0);   // 1 小節 16px = 旗の幅に何小節も入る縮小表示
        std::vector<MeterChange> meters { MeterChange { 10, 3, 4 } };
        int updates = 0;
        r.setMeterChanges(meters);
        r.onMeterChangesUpdated = [&](const std::vector<MeterChange>&) { ++updates; };
        auto ev = [&rc](float x, float y)
        {
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), { x, y },
                                    juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier),
                                    0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &rc, &rc, juce::Time::getCurrentTime(), { x, y },
                                    juce::Time::getCurrentTime(), 1, false);
        };
        // 11 小節目 = 160px。旗は右へ伸びる
        rc.mouseDown(ev(168.0f, 36.0f));
        rc.mouseDrag(ev(170.0f, 36.0f));
        rc.mouseUp(ev(170.0f, 36.0f));
        expectEquals(updates, 0, "meter flag stays on a shaky click");
        rc.mouseDown(ev(168.0f, 36.0f));
        rc.mouseDrag(ev(260.0f, 36.0f));
        rc.mouseUp(ev(260.0f, 36.0f));
        expect(updates > 0, "a real drag still moves the flag");
    }

    // Cmd+クリックは追加だけ。押したまま動かしても、前にクリックした所からの範囲指定や拡大縮小にならない
    void testRulerAddClicks()
    {
        beginTest("Cmd+click on the ruler only adds, and overlapping flags pick the one in front");
        TimelineRuler r;
        juce::Component& rc = r;
        r.setSize(1200, 80);
        r.setBpm(120.0);
        r.setPixelsPerBeat(50.0);   // 1 秒 = 100px
        int added = 0, tempos = 0, meters = 0, ranges = 0, zooms = 0, seeks = 0, named = -1;
        r.onAddMarker      = [&](double)              { ++added; };
        r.onEditBpm        = [&](double)              { ++tempos; };
        r.onEditMeter      = [&](int)                 { ++meters; };
        r.onSetLoopRange   = [&](double, double)      { ++ranges; };
        r.onZoomDragged    = [&](double, double, int) { ++zooms; };
        r.onSeek           = [&](double)              { ++seeks; };
        r.onEditMarkerName = [&](int i)               { named = i; };
        auto ev = [&rc](float x, float y, float downX, float downY, int mods)
        {
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), { x, y },
                                    juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier | mods),
                                    0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &rc, &rc, juce::Time::getCurrentTime(), { downX, downY },
                                    juce::Time::getCurrentTime(), 1, x != downX || y != downY);
        };
        rc.mouseDown(ev(300.0f, 55.0f, 300.0f, 55.0f, 0));
        rc.mouseUp(ev(300.0f, 55.0f, 300.0f, 55.0f, 0));
        expectEquals(seeks, 1, "a plain click moves the playhead");
        for (const float y : { 8.0f, 22.0f, 36.0f, 55.0f })
        {
            const int cmd = juce::ModifierKeys::commandModifier;
            rc.mouseDown(ev(600.0f, y, 600.0f, y, cmd));
            rc.mouseDrag(ev(640.0f, y, 600.0f, y, cmd));
            rc.mouseDrag(ev(600.0f, y + 40.0f, 600.0f, y, cmd));
            rc.mouseUp(ev(600.0f, y + 40.0f, 600.0f, y, cmd));
        }
        expect(added == 2 && tempos == 1 && meters == 1, "one thing added per click");
        expect(ranges == 0 && zooms == 0 && seeks == 1, "and nothing else happens");

        r.setMarkers({ { 1.0, "A" }, { 1.05, "B" }, { 3.0, "C" } });   // 100px / 105px / 300px
        const auto nameAt = [&](float x) { named = -1; rc.mouseDoubleClick(ev(x, 5.0f, x, 5.0f, 0)); return named; };
        expectEquals(nameAt(101.0f), 0, "the visible edge of the one behind");
        expectEquals(nameAt(108.0f), 1, "the one drawn in front");
        expectEquals(nameAt(305.0f), 2, "one on its own");
        expectEquals(nameAt(200.0f), -1, "between them");
    }

    void testShakyClick()
    {
        beginTest("a click that moves a pixel or two changes nothing");
        Scene s(1);
        auto* c = s.add(0, 1.13, 3.0, 0.5);   // グリッドから外れた録音
        c->setFadeInSecs(0.4);
        s.drag({ s.x(2.6), s.y(0) }, { s.x(2.6) + 2.0f, s.y(0) + 1.0f });
        expectWithinAbsoluteError(c->getStartPosition(), 1.13, 1.0e-9, "move: the clip stays off the grid");
        s.drag({ s.x(1.13) + 3.0f, s.y(0) }, { s.x(1.13) + 5.0f, s.y(0) });
        expectWithinAbsoluteError(c->getStartPosition(), 1.13, 1.0e-9, "left edge: start unchanged");
        s.drag({ s.x(4.13) - 3.0f, s.y(0) }, { s.x(4.13) - 5.0f, s.y(0) });
        expectWithinAbsoluteError(c->getDuration(), 3.0, 1.0e-9, "right edge: length unchanged");
        const float chipY = (float) (s.tv.getScene().layout.area().getY() + 4);
        s.drag({ s.x(1.53) + 5.0f, chipY }, { s.x(1.53) + 6.0f, chipY });
        expectWithinAbsoluteError(c->getFadeInSecs(), 0.4, 1.0e-9, "fade handle: fade unchanged");
        expect(! s.undo.canUndo(), "nothing was added to the undo history");

        s.drag({ s.x(2.6), s.y(0) }, { s.x(3.1), s.y(0) });
        expectWithinAbsoluteError(c->getStartPosition(), 1.5, 1.0e-6, "a real drag still snaps to the grid");

        // 重なりの後ろにあるクリップを選んだだけで前後が入れ替わらない
        Scene t(1);
        auto* back  = t.add(0, 0.0, 4.0);
        auto* front = t.add(0, 3.0, 3.0);
        t.drag({ t.x(1.5), t.y(0) }, { t.x(1.5) + 1.0f, t.y(0) });
        expectEquals((int) t.clips(0).size(), 2, "both clips are there");
        if (t.clips(0).size() == 2)
            expect(t.clips(0)[0].get() == back && t.clips(0)[1].get() == front, "a click keeps the stacking order");

        // クロスフェードの真ん中と両端
        for (const double at : { 2.75, 2.5, 3.0 })
        {
            Scene x(1);
            auto* a = x.add(0, 0.0, 3.0);
            auto* b = x.add(0, 2.5, 3.0, 1.0);
            a->setFadeOutSecs(0.5);
            b->setFadeInSecs(0.5);
            const auto was = [&] { return std::vector<double> { a->getDuration(), a->getFadeOutSecs(), b->getStartPosition(), b->getDuration(), b->getFileOffset(), b->getFadeInSecs() }; };
            const auto before = was();
            x.drag({ x.x(at), x.y(0) }, { x.x(at) + 2.0f, x.y(0) + 1.0f });
            expect(was() == before && ! x.undo.canUndo(), "crossfade at " + juce::String(at) + ": a shaky click changes nothing");
            x.drag({ x.x(at), x.y(0) }, { x.x(at) - 20.0f, x.y(0) });
            expect(was() != before && x.undo.canUndo(), "crossfade at " + juce::String(at) + ": a real drag still works");
        }
    }

    void testGroupToOtherTrack()
    {
        beginTest("dragging several clips to another track moves all of them, in one undo step");
        Scene s(3);
        s.add(0, 1.0, 1.5);
        s.add(0, 4.0, 1.5);
        s.add(1, 4.0, 1.5);
        auto grabAll = [&s]
        {
            s.shiftClick({ s.x(1.9), s.y(0) });
            s.shiftClick({ s.x(4.9), s.y(0) });
            s.shiftClick({ s.x(4.9), s.y(1) });
        };
        grabAll();
        s.drag({ s.x(1.9), s.y(0) }, { s.x(2.4), s.y(1) });
        expectEquals((int) s.clips(0).size(), 0, "the first track is empty");
        expect(s.clips(1).size() == 2 && s.at(1, 1.5) && s.at(1, 4.5), "both clips of track 1 are on track 2");
        expect(s.clips(2).size() == 1 && s.at(2, 4.5), "the clip of track 2 moved down by one as well");
        s.undo.undo();
        expect(s.clips(0).size() == 2 && s.at(0, 1.0) && s.at(0, 4.0), "one undo brings track 1 back");
        expect(s.clips(1).size() == 1 && s.at(1, 4.0) && s.clips(2).empty(), "one undo brings track 2 back");

        // 下にもうトラックが無い分がある時は、上下には動かさず横だけ動く (元に戻せる)
        s.tv.clearSelectionsAfterExternalEdit();
        grabAll();
        s.drag({ s.x(1.9), s.y(0) }, { s.x(2.4), s.y(2) });
        expect(s.at(0, 1.5) && s.at(0, 4.5) && s.at(1, 4.5) && s.clips(2).empty(), "no room below: horizontal only");
        s.undo.undo();
        expect(s.at(0, 1.0) && s.at(0, 4.0) && s.at(1, 4.0), "the horizontal move can be undone");
    }

    // 複数選んだうち、どのクリップをつかんでも、つかんだものが基準になる
    void testGrabAnyOfTheGroup()
    {
        beginTest("with several clips selected, the clip under the mouse is the one that is edited");
        const double starts[] = { 1.0, 4.0 };
        for (int grabbed : { 0, 1 })
            for (int primary : { 0, 1 })
            {
                Scene s(1);
                s.add(0, 1.0, 1.5);
                s.add(0, 4.0, 2.0);
                auto* g = s.at(0, starts[grabbed]);
                auto* o = s.at(0, starts[1 - grabbed]);
                g->setFadeInSecs(0.4);
                const double gStart = g->getStartPosition(), gDur = g->getDuration();
                const double oStart = o->getStartPosition(), oDur = o->getDuration(), oFade = o->getFadeInSecs();
                auto same = [&] (AudioClip* c, double st, double d)
                { return std::abs(c->getStartPosition() - st) < 1.0e-6 && std::abs(c->getDuration() - d) < 1.0e-6; };
                auto select = [&]
                {
                    s.tv.clearSelectionsAfterExternalEdit();
                    s.shiftClick({ s.x(starts[1 - primary] + 0.9), s.y(0) });
                    s.shiftClick({ s.x(starts[primary] + 0.9), s.y(0) });
                };
                const auto tag = " (grabbed " + juce::String(grabbed) + ", selected last " + juce::String(primary) + ")";

                select();
                s.drag({ s.x(gStart + 0.9), s.y(0) }, { s.x(gStart + 1.4), s.y(0) });
                expect(same(g, gStart + 0.5, gDur) && same(o, oStart + 0.5, oDur), "both move by the same amount" + tag);
                expect(s.undo.undo(), "the move can be undone" + tag);
                expect(same(g, gStart, gDur) && same(o, oStart, oDur), "undo brings both back" + tag);

                select();
                s.drag({ s.x(gStart + gDur) - 3.0f, s.y(0) }, { s.x(gStart + gDur - 0.5), s.y(0) });
                expect(same(g, gStart, gDur - 0.5) && same(o, oStart, oDur), "only the grabbed edge moves" + tag);
                expect(s.undo.undo(), "the trim can be undone" + tag);
                expect(same(g, gStart, gDur) && same(o, oStart, oDur), "undo brings the length back" + tag);

                select();
                const float chipY = (float) (s.tv.getScene().layout.area().getY() + 4);
                s.drag({ s.x(gStart + 0.4) + 5.0f, chipY }, { s.x(gStart + 0.6) + 5.0f, chipY });
                expect(g->getFadeInSecs() > 0.5, "the grabbed fade gets longer" + tag);
                expect(same(o, oStart, oDur) && std::abs(o->getFadeInSecs() - oFade) < 1.0e-9, "the other clip is untouched" + tag);
                expect(s.undo.undo(), "the fade can be undone" + tag);
                expectWithinAbsoluteError(g->getFadeInSecs(), 0.4, 1.0e-6, "undo brings the fade back" + tag);
            }
    }

    void testGroupKeepsCrossfade()
    {
        beginTest("clips crossfaded with each other move together without being cut");
        for (const bool toOther : { false, true })
        {
            Scene s(2);
            auto* a = s.add(0, 0.0, 3.0);
            auto* b = s.add(0, 2.5, 3.0, 1.0);
            a->setFadeOutSecs(0.5);
            b->setFadeInSecs(0.5);
            s.shiftClick({ s.x(1.5), s.y(0) });
            s.shiftClick({ s.x(4.2), s.y(0) });
            s.drag({ s.x(1.5), s.y(0) }, { s.x(6.5), s.y(toOther ? 1 : 0) });
            const int t = toOther ? 1 : 0;
            auto* na = s.at(t, 5.0);
            auto* nb = s.at(t, 7.5);
            expect(na != nullptr && nb != nullptr, "both clips moved by the same amount");
            if (na == nullptr || nb == nullptr) continue;
            expectWithinAbsoluteError(na->getDuration(), 3.0, 1.0e-6, "left clip keeps its length");
            expectWithinAbsoluteError(nb->getDuration(), 3.0, 1.0e-6, "right clip keeps its length");
            expectWithinAbsoluteError(na->getFadeOutSecs(), 0.5, 1.0e-6, "fade-out kept");
            expectWithinAbsoluteError(nb->getFadeInSecs(), 0.5, 1.0e-6, "fade-in kept");
        }
    }

    void testCrossfadeDragKeepsEnvelope()
    {
        beginTest("dragging a crossfade keeps the volume curve in place against the sound");
        for (const bool centre : { true, false })
        {
            Scene s(1);
            auto* a = s.add(0, 0.0, 3.0);
            auto* b = s.add(0, 2.5, 3.0, 1.0);
            a->setFadeOutSecs(0.5);
            b->setFadeInSecs(0.5);
            b->getGainPointsRW() = { { 1.0, 0.0f }, { 2.0, -12.0f } };   // 曲の 3.5 秒 / 4.5 秒
            const float from = centre ? s.x(2.75) : s.x(2.5);
            s.drag({ from, s.y(0) }, { from - 40.0f, s.y(0) });           // 0.2 秒左へ
            expectWithinAbsoluteError(b->getStartPosition(), 2.3, 1.0e-6, "right clip starts earlier");
            const auto& pts = b->getGainPoints();
            expect(! pts.empty(), "curve kept");
            if (! pts.empty())
                expectWithinAbsoluteError(b->getStartPosition() + pts.back().time, 4.5, 1.0e-6, "curve stays with the sound");
        }
    }
};

static TimelineDragTests timelineDragTests;

} // namespace
