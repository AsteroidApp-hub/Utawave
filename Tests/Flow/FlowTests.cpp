// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 画面を通した流れのテスト。ボタンやキーが呼ぶのと同じ入口から本物の MainComponent を動かし、
// 画面・ファイル・録音した中身 (1 サンプル単位) を確かめる。機器は FlowDevice (仮のもの)。

#include "FlowCommon.h"
#include "../../Source/VST/PluginChain.h"
#include "../../Source/Audio/builtin/BuiltInFactory.h"

// ── 新規作成 → 録音 → 保存 → 開く ──
struct FlowRecordSaveReopen : FlowTest
{
    FlowRecordSaveReopen() : FlowTest("record, save, reopen") {}
    void runTest() override
    {
        const auto f = projectPath("Song");
        juce::File wav;
        double dur = 0.0;

        beginTest("new project: record two tracks at once");
        {
            App app;
            const auto untitled = app.untitledDir();
            create(app, f);
            expect(RecentProjects::load().contains(f), "listed in recent projects");
            auto* mono = app.addTrack();
            auto* stereo = app.addTrack(true);
            expect(app.dirty(), "adding a track is a change");
            app.arm(mono); app.arm(stereo);
            app.pressRecord();
            expect(app.recording() && app.playing(), "recording started");
            expect(app.waitForPosition(0.6), "time moves");
            draw(app);
            app.pressStop();
            pump(100);
            expect(! app.recording() && ! app.playing(), "stopped");
            expectWithinAbsoluteError(app.pos(), 0.0, 1.0e-6, "returns to where it started");

            for (auto* t : { mono, stereo })
            {
                expectEquals(clipCount(t, 0), 1, "clip on the main lane");
                expectEquals(takeCount(t), 1, "copy on a take lane");
                if (clipCount(t, 0) != 1) return;
                auto* c = mainClip(t);
                expectStartsAt(c, 0.0);
                expectGreaterThan(c->getEndPosition(), 0.55);
                expect(c->getFile().isAChildOf(f.getParentDirectory().getChildFile("Audio")), "saved in the Audio folder");
                expectGapless(c->getFile(), t == stereo ? 2 : 1);
                expectInPlace(c);
            }
            wav = fileOf(mainClip(mono));
            dur = durationOf(mainClip(mono));
            expect(app.dirty(), "a recording is a change");
            app.arm(mono, false); app.arm(stereo, false);
            expectAudible(app, 0.1);

            app.pressSave();
            expect(! app.dirty(), "saved");
            expectNoDialog("after saving");
            expect(untitled.isDirectory(), "temporary folder exists while the app runs");
        }

        beginTest("reopen in a fresh window: same content, still sounds");
        {
            App app;
            expect(app.mc.openExistingProject(f), "open");
            expectNoDialog("after opening");
            expect(! app.dirty(), "opening is not a change");
            expectEquals(app.tracks().getTrackCount(), 2);
            if (app.tracks().getTrackCount() != 2) return;
            auto* t = app.tracks().getTrack(0);
            expect(! t->isStereo() && app.tracks().getTrack(1)->isStereo(), "mono / stereo kept");
            expectEquals(clipCount(t, 0), 1);
            expectEquals(takeCount(t), 1);
            auto* c = mainClip(t);
            expect(c->getFile() == wav, "same file");
            expectWithinAbsoluteError(c->getDuration(), dur, 1.0e-6);
            draw(app);
            expectAudible(app, 0.1);
            expect(! app.dirty(), "listening is not a change");
        }
    }
};
static FlowRecordSaveReopen flowRecordSaveReopen;

// ── 閉じる時の確認 ──
struct FlowClose : FlowTest
{
    FlowClose() : FlowTest("closing with unsaved changes") {}
    void runTest() override
    {
        const auto f = projectPath("Close");
        const auto ask = "変更を保存しますか?";
        auto tracksInFile = [&] { App a; a.mc.openExistingProject(f); return a.tracks().getTrackCount(); };

        beginTest("nothing changed: closes without asking");
        {
            App app;
            create(app, f);
            int closed = 0;
            app.mc.confirmCloseIfDirty([&] { ++closed; });
            expectEquals(closed, 1);
            expectNoDialog("clean project");
        }
        beginTest("cancel, then don't save: the file is untouched");
        {
            App app;
            app.mc.openExistingProject(f);
            app.addTrack();
            int closed = 0;
            answering({ { ask, "キャンセル" } }, [&] { app.mc.confirmCloseIfDirty([&] { ++closed; }); });
            expectEquals(closed, 0, "cancel keeps the project open");
            expect(app.dirty() && app.tracks().getTrackCount() == 1, "nothing lost by cancelling");
            answering({ { ask, "保存しない" } }, [&] { app.mc.confirmCloseIfDirty([&] { ++closed; }); });
            expectEquals(closed, 1);
        }
        expectEquals(tracksInFile(), 0, "not saved");

        beginTest("save: closes after writing the file");
        {
            App app;
            app.mc.openExistingProject(f);
            app.addTrack();
            int closed = 0;
            answering({ { ask, "保存" } }, [&]
            { app.mc.confirmCloseIfDirty([&] { ++closed; expect(! app.dirty(), "saved before closing"); }); });
            expectEquals(closed, 1);
        }
        expectEquals(tracksInFile(), 1, "saved");

        beginTest("while recording: the take is kept and asked about");
        {
            App app;
            app.mc.openExistingProject(f);
            app.arm(app.tracks().getTrack(0));
            app.pressRecord();
            app.waitForPosition(0.4);
            int closed = 0;
            answering({ { ask, "保存", [&] { expect(! app.recording(), "recording stopped first"); } } },
                      [&] { app.mc.confirmCloseIfDirty([&] { ++closed; }); });
            expectEquals(closed, 1);
        }
        {
            App app;
            app.mc.openExistingProject(f);
            expectNoDialog("after reopening");
            auto* t = app.tracks().getTrack(0);
            expectEquals(clipCount(t, 0), 1, "take saved");
            if (clipCount(t, 0) == 1) expectGapless(fileOf(mainClip(t)));
        }

        beginTest("menu commands are ignored while a dialog is open");
        {
            App app;
            app.mc.openExistingProject(f);
            app.addTrack();
            int newProjects = 0;
            app.mc.onNewProject = [&] { ++newProjects; };
            answering({ { ask, "保存しない", [&] { app.mc.menuItemSelected(1, 0); } } },   // 2 回目は無視される
                      [&] { app.mc.menuItemSelected(1, 0); });
            expectEquals(newProjects, 1);
        }

        beginTest("turning an effect knob counts as an unsaved change");
        {
            App app;
            app.mc.openExistingProject(f);
            const auto tryKnob = [&] (PluginChain& chain, const char* where)
            {
                chain.insertPluginAt(0, BuiltInFactory::create("utawave.comp"));
                pump(200);   // 挿したこと自体の「変更あり」が届いてから保存する
                app.saveTo(f);
                pump(200);   // つまみを見る処理 (1 秒に 20 回) が数回通るまで
                expect(! app.dirty(), juce::String(where) + ": clean until the knob is touched");
                auto* fx = dynamic_cast<BuiltInEffect*>(chain.getPlugin(0));
                expect(fx != nullptr, where);
                if (fx == nullptr) return;
                fx->setP(0, fx->getP(0) - 3.0f);
                expect(waitFor([&] { return app.dirty(); }), juce::String(where) + ": unsaved after the knob");
                app.saveTo(f);
            };
            tryKnob(app.tracks().getTrack(0)->getPluginChain(), "track");
            tryKnob(app.engine().getMasterChain(), "master");
        }
        {
            App app;
            app.mc.openExistingProject(f);
            pump(300);
            expect(app.engine().getMasterChain().getPlugin(0) != nullptr, "effects restored");
            expect(! app.dirty(), "opening a song with effects is not a change");
        }
    }
};
static FlowClose flowClose;

// ── 自動保存と復旧 ──
struct FlowAutoSave : FlowTest
{
    FlowAutoSave() : FlowTest("auto save and recovery") {}
    void runTest() override
    {
        const auto f = projectPath("Auto");
        const auto backups = f.getParentDirectory().getChildFile("Backup");
        const auto ask = "自動保存から復旧";

        beginTest("auto save writes a backup and the project, not while recording");
        {
            App app;
            create(app, f);
            const auto tone = root.getChildFile("src").getChildFile("tone.wav");
            writeTone(tone, 1.0);
            app.timeline().onImportAudioFiles({ tone }, 0.0, -1);
            app.pressSave();
            app.autoSave();
            expectEquals(BackupManager::list(backups, "Auto").size(), 0, "nothing to save");

            auto* t = app.addTrack();
            app.arm(t);
            app.seek(2.0);
            app.pressRecord();
            app.waitForPosition(2.2);
            app.autoSave();
            expectEquals(BackupManager::list(backups, "Auto").size(), 0, "no auto save while recording");
            expect(app.dirty());
            app.waitForPosition(2.4);
            app.pressStop();
            pump(60);
            app.autoSave();
            expect(! app.dirty(), "auto save counts as saving");
            expectEquals(BackupManager::list(backups, "Auto").size(), 1);
            expect(! BackupManager::shouldOfferRecovery(backups, "Auto", f), "project is newer than its backup");
        }
        const auto newest = BackupManager::newest(backups, "Auto");
        {
            App app;
            app.mc.openExistingProject(f);
            expectNoDialog("no recovery after a normal auto save");
            expectEquals(app.tracks().getTrackCount(), 2);
        }

        // 本体を書く前に落ちた状態を作る: 本体は古い内容 (トラック 0 本)・控えは 2 本
        auto crashedBeforeSaving = [&]
        {
            const auto empty = projectPath("Empty");
            { App a; create(a, empty); }
            f.replaceWithText(empty.loadFileAsString());
            f.setLastModificationTime(newest.getLastModificationTime() - juce::RelativeTime::seconds(60));
        };

        beginTest("recover: everything is back, saved, and not asked again");
        crashedBeforeSaving();
        {
            App app;
            answering({ { ask, "復旧", [&] { expectEquals(app.tracks().getTrackCount(), 0, "old content first"); } } },
                      [&] { app.mc.openExistingProject(f); });
            expectEquals(app.tracks().getTrackCount(), 2, "recovered");
            expect(app.projectFile() == f, "still the same project");
            expect(! app.dirty());
            expectNoDialog("no missing files after recovery");
            app.tracks().forEachAudioClip([&](AudioClip& c)
            {
                expect(c.getFile().isAChildOf(f.getParentDirectory().getChildFile("Audio")) && c.getFile().existsAsFile(),
                       "recovered clip finds its audio");
                return true;
            });
            expectAudible(app, 0.1);
        }
        {
            App app;
            app.mc.openExistingProject(f);
            expectNoDialog("not asked twice");
            expectEquals(app.tracks().getTrackCount(), 2, "recovered content was saved");
        }

        beginTest("discard: the project stays as it is, backups stay, not asked again");
        crashedBeforeSaving();
        {
            App app;
            answering({ { ask, "破棄" } }, [&] { app.mc.openExistingProject(f); });
            expectEquals(app.tracks().getTrackCount(), 0);
            expect(newest.existsAsFile(), "backup kept");
        }
        {
            App app;
            app.mc.openExistingProject(f);
            expectNoDialog("not asked after discarding");
        }

        beginTest("never saved: auto save keeps a backup, an unused temporary folder is removed");
        juce::File used, unused;
        {
            App app;
            unused = app.untitledDir();
            expect(unused.isDirectory());
        }
        expect(! unused.exists(), "unused temporary folder removed");
        pump(1100);   // 仮フォルダの名前は秒単位
        {
            App app;
            used = app.untitledDir();
            app.addTrack();
            app.autoSave();
            expect(app.dirty(), "still needs a name");
            expectEquals(BackupManager::list(used.getChildFile("Backup"), {}).size(), 1);
        }
        expect(used.isDirectory(), "temporary folder with a backup is kept");
    }
};
static FlowAutoSave flowAutoSave;

// ── 録音を始める前の案内 ──
struct FlowRecordGuards : FlowTest
{
    FlowRecordGuards() : FlowTest("starting to record") {}
    void runTest() override
    {
        const auto prep = "録音の準備";
        App app;
        create(app, projectPath("Guards"));

        beginTest("no track: explains instead of just playing");
        auto idle = [&] { expect(! app.playing() && ! app.recording(), "nothing runs behind the dialog"); };
        answering({ { prep, "OK", idle } }, [&] { app.pressRecord(); });

        beginTest("track not armed: cancel does nothing, accept records");
        auto* t = app.addTrack();
        answering({ { prep, "キャンセル", idle } }, [&] { app.pressRecord(); });
        expect(! app.playing() && ! app.recording() && ! t->isRecArmed());
        answering({ { prep, "録音する" } }, [&] { app.press('r', 0, 'r'); });
        expect(app.recording() && t->isRecArmed(), "armed and recording");
        app.waitForPosition(0.3);
        app.press(juce::KeyPress::spaceKey, 0, ' ');
        pump(60);
        expect(! app.recording() && ! app.playing(), "space stops the recording");
        expectEquals(clipCount(t, 0), 1);

        beginTest("only a track with audio: never records over it by surprise");
        app.arm(t, false);
        answering({ { prep, "OK" } }, [&] { app.pressRecord(); });
        expect(! app.recording());
        expectEquals(clipCount(t, 0), 1);

        beginTest("the chosen input does not exist on this device");
        app.arm(t);
        t->setInputChannel(5);
        answering({ { "録音を開始できません", "OK" } }, [&] { app.pressRecord(); });
        expect(! app.recording() && ! app.playing());
        t->setInputChannel(1);
        app.seek(1.0);
        app.record(0.3);
        const auto clips = sortedClips(t, 0);
        expectEquals((int) clips.size(), 2);
        if (clips.size() == 2) expectGapless(clips[1]->getFile(), 1, 1);   // 入力 2 が録れている

        beginTest("while recording: seeking, looping and tempo changes are refused");
        app.seek(3.0);
        app.pressRecord();
        app.waitForPosition(3.1);
        app.seek(0.0);
        expectGreaterThan(app.pos(), 3.0, "seek ignored");
        app.timeline().getRuler().onSetLoopRange(3.0, 3.2);
        app.toolbar().onLoopToggle(true);
        const double tempo = app.settings().initialBpm;
        app.toolbar().onBpmChanged(200.0);
        expectWithinAbsoluteError(app.settings().initialBpm, tempo, 1.0e-9, "tempo kept");
        app.pressUndo();
        expect(app.recording(), "undo ignored");
        app.waitForPosition(3.5);
        expectGreaterThan(app.pos(), 3.4, "did not loop");
        app.pressStop();
        pump(60);
        expectEquals(clipCount(t, 0), 3);
    }
};
static FlowRecordGuards flowRecordGuards;

// ── パンチイン (再生中の録音) と取り消し ──
struct FlowPunchIn : FlowTest
{
    FlowPunchIn() : FlowTest("punch-in and undo") {}
    void runTest() override
    {
        App app;
        create(app, projectPath("Punch"));

        beginTest("record over the middle of an earlier take, on two tracks");
        auto* a = app.addTrack();
        auto* b = app.addTrack();
        app.arm(a); app.arm(b);
        app.record(1.6);
        app.seek(0.0);
        const auto firstFile = fileOf(mainClip(a));
        const double firstDur = durationOf(mainClip(a));
        const double firstEnd = mainClip(a) != nullptr ? mainClip(a)->getEndPosition() : 0.0;

        app.pressPlay();
        app.waitForPosition(0.5);
        app.pressRecord();
        expect(app.recording());
        app.waitForPosition(1.0);
        draw(app);
        app.pressRecord();   // 録音だけ止めて再生は続く
        expect(! app.recording() && app.playing(), "keeps playing after punching out");
        app.pressStop();
        pump(60);

        for (auto* t : { a, b })
        {
            const auto c = sortedClips(t, 0);
            expectEquals((int) c.size(), 3, "left, new, right");
            if (c.size() != 3) return;
            expect(c[0]->getFile() != c[1]->getFile() && c[0]->getFile() == c[2]->getFile());
            for (int i = 0; i < 2; ++i)
                expectWithinAbsoluteError(c[(size_t) i]->getEndPosition() - c[(size_t) i + 1]->getStartPosition(), 0.030, 0.002,
                                          "30 ms crossfade");
            expectWithinAbsoluteError(c[2]->getEndPosition(), firstEnd, 1.0e-3, "the end is untouched");
            for (auto* clip : c) { expectGapless(clip->getFile()); expectInPlace(clip); }
            expectEquals(takeCount(t), 2, "both takes kept");
        }

        beginTest("one undo restores the earlier take, redo brings the punch back");
        app.pressUndo();
        for (auto* t : { a, b })
        {
            expectEquals(clipCount(t, 0), 1);
            expectEquals(takeCount(t), 1);
            expectWithinAbsoluteError(durationOf(mainClip(t)), firstDur, 1.0e-6);
        }
        expect(fileOf(mainClip(a)) == firstFile);
        app.pressRedo();
        for (auto* t : { a, b })
        {
            expectEquals(clipCount(t, 0), 3);
            for (auto* clip : sortedClips(t, 0)) expectInPlace(clip);
        }
        expectAudible(app, 0.6);

        beginTest("undo everything, then redo everything");
        while (app.undo().canUndo()) app.pressUndo();
        expectEquals(app.tracks().getTrackCount(), 0);
        while (app.undo().canRedo()) app.pressRedo();
        expectEquals(app.tracks().getTrackCount(), 2);
        expect(app.tracks().getTrack(0) == a, "same track comes back");
        expectEquals(clipCount(a, 0), 3);
        draw(app);
    }
};
static FlowPunchIn flowPunchIn;

// ── ループ録音 ──
struct FlowLoopRecording : FlowTest
{
    FlowLoopRecording() : FlowTest("loop recording") {}
    void runTest() override
    {
        auto first = std::make_unique<App>();   // 仮の機器は 1 つのアプリにしか付けられないので、開き直す前に閉じる
        App& app = *first;
        const auto f = projectPath("Loop");
        create(app, f);
        auto* t = app.addTrack();
        app.arm(t);

        beginTest("each round becomes a take, the last one is on the main lane");
        app.timeline().getRuler().onSetLoopRange(0.5, 1.3);
        app.toolbar().onLoopToggle(true);
        app.seek(0.5);
        app.pressRecord();
        // 周回の数は、位置が先頭へ戻るより一瞬早く増える。その瞬間を「3 周目の途中」と間違えないよう、末尾の近くは除く
        expect(waitFor([&] { return app.engine().getLoopWrapCount() >= 2 && app.pos() > 0.9 && app.pos() < 1.2; }), "looped twice");
        draw(app);
        app.pressStop();
        pump(100);
        expectEquals(takeCount(t), 3, "three takes");
        for (int li = 1; li < t->getLaneCount(); ++li)
            for (auto* c : sortedClips(t, li)) expectInPlace(c);
        const auto main = sortedClips(t, 0);
        expectEquals((int) main.size(), 1, "last take on the main lane");
        if (main.size() != 1) return;
        expectWithinAbsoluteError(main[0]->getStartPosition(), 0.5, 1.0e-3);
        expectInPlace(main[0]);
        expectGapless(main[0]->getFile());

        beginTest("the three takes are different performances");
        std::vector<double> offsets;
        for (int li = 1; li < t->getLaneCount(); ++li)
            for (auto* c : sortedClips(t, li)) offsets.push_back(c->getFileOffset());
        std::sort(offsets.begin(), offsets.end());
        expect(std::adjacent_find(offsets.begin(), offsets.end(), [](double x, double y) { return y - x < 0.5; }) == offsets.end());

        beginTest("undo removes the takes one by one");
        app.pressUndo();
        expectEquals(takeCount(t), 2);
        app.pressUndo();
        expectEquals(takeCount(t), 1);
        app.pressRedo(); app.pressRedo();
        expectEquals(takeCount(t), 3);

        beginTest("R around the loop point: every sound after it is kept");
        {
            const double from = 2.0, to = 2.6;
            app.timeline().getRuler().onSetLoopRange(from, to);
            juce::Random r(7);
            std::set<juce::String> seen;
            for (int li = 0; li < t->getLaneCount(); ++li) for (auto* c : sortedClips(t, li)) seen.insert(c->getFile().getFileName());
            for (int i = 0; i < 8; ++i)
            {
                app.seek(from + 0.3);
                app.pressPlay();
                const double aim = to - 0.03 * r.nextDouble();
                expect(waitFor([&] { return app.pos() >= aim || app.pos() < from + 0.2; }));
                app.pressRecord();
                int already = 0; double began = 0.0;   // 押し終えた時点の周回と位置 (読む間に折り返したら読み直す)
                do { already = app.engine().getLoopWrapCount(); began = app.pos(); } while (already != app.engine().getLoopWrapCount());
                expect(waitFor([&] { return app.engine().getLoopWrapCount() > already && app.pos() > from + 0.35 && app.pos() < from + 0.5; }), "looped");
                const double sung = (app.engine().getLoopWrapCount() - already) * (to - from) + app.pos() - began;
                app.pressStop();
                pump(60);
                double kept = 0.0;
                std::set<juce::String> files;
                for (int li = 1; li < t->getLaneCount(); ++li)
                    for (auto* c : sortedClips(t, li))
                        if (seen.count(c->getFile().getFileName()) == 0)
                        {
                            files.insert(c->getFile().getFileName());
                            kept += c->getDuration();
                            expectInPlace(c);
                        }
                expectEquals((int) files.size(), 1);
                expectGreaterThan(kept, sung - 0.1, "try " + juce::String(i) + ": nothing is missing");
                expectLessThan(kept, sung + 0.2, "try " + juce::String(i) + ": no empty takes");
                seen.insert(files.begin(), files.end());
            }
            app.timeline().getRuler().onSetLoopRange(0.5, 1.3);
            for (int i = 0; i < 40 && takeCount(t) > 3; ++i) app.pressUndo();
            expectEquals(takeCount(t), 3);
        }

        beginTest("save and reopen keeps every take and the loop range");
        app.pressSave();
        first.reset();
        App again;
        again.mc.openExistingProject(f);
        expectNoDialog("after reopening");
        auto* t2 = again.tracks().getTrack(0);
        expectEquals(takeCount(t2), 3);
        expectWithinAbsoluteError(FLOW_GET(again.mc, loopStartSecs), 0.5, 1.0e-6);
        expectWithinAbsoluteError(FLOW_GET(again.mc, loopEndSecs), 1.3, 1.0e-6);
        expect(FLOW_GET(again.mc, loopActive));
    }
};
static FlowLoopRecording flowLoopRecording;

// ── 録り直し (Q) ──
struct FlowRetake : FlowTest
{
    FlowRetake() : FlowTest("retake") {}
    void runTest() override
    {
        App app;
        create(app, projectPath("Retake"));
        const auto audio = app.projectFile().getParentDirectory().getChildFile("Audio");
        auto* t = app.addTrack();
        app.arm(t);
        auto wavs = [&] { return audio.findChildFiles(juce::File::findFiles, false, "*.wav").size(); };

        beginTest("Q while stopped does nothing");
        app.press('q', 0, 'q');
        expect(! app.recording() && ! app.playing());

        beginTest("default: the failed take disappears completely");
        app.seek(1.0);
        app.pressRecord();
        app.waitForPosition(1.4);
        app.press('q', 0, 'q');
        expect(app.recording(), "recording again");
        expectLessThan(app.pos(), 1.3, "from where it started");
        expectEquals(wavs(), 1, "the failed file is gone");
        app.waitForPosition(1.5);
        app.pressStop();
        pump(60);
        expectEquals(clipCount(t, 0), 1);
        expectEquals(takeCount(t), 1);
        expectStartsAt(mainClip(t), 1.0);
        expectGapless(fileOf(mainClip(t)));
        expectInPlace(mainClip(t));
        app.pressUndo();
        expectEquals(clipCount(t, 0), 0, "one undo removes the recording");

        beginTest("option on: the failed take is kept on a take lane only");
        app.prefs().retakeKeepsTake = true;
        app.seek(3.0);
        app.pressRecord();
        app.waitForPosition(3.4);
        app.press('q', 0, 'q');
        expect(app.recording());
        expectEquals(clipCount(t, 0), 0, "not on the main lane");
        expectEquals(takeCount(t), 1);
        app.waitForPosition(3.5);
        app.pressStop();
        pump(60);
        expectEquals(clipCount(t, 0), 1);
        expectEquals(takeCount(t), 2);
        for (int li = 1; li < t->getLaneCount(); ++li)
            for (auto* c : sortedClips(t, li)) { expectGapless(c->getFile()); expectInPlace(c); }
    }
};
static FlowRetake flowRetake;

// ── カウントインと、機器の遅れの補正 ──
struct FlowTiming : FlowTest
{
    FlowTiming() : FlowTest("count-in and latency") {}
    void runTest() override
    {
        beginTest("count-in: the clip starts at the chosen bar, the lead-in is kept in the file");
        {
            App app;
            create(app, projectPath("CountIn"));
            app.toolbar().onBpmChanged(240.0);   // 1 小節 = 1 秒
            app.toolbar().onCountInChanged(1);
            auto* t = app.addTrack();
            app.arm(t);
            app.seek(2.0);
            app.pressRecord();
            expectLessThan(app.pos(), 1.5, "starts one bar earlier");
            app.waitForPosition(2.4);
            app.pressStop();
            pump(60);
            expectWithinAbsoluteError(app.pos(), 2.0, 1.0e-6, "returns to the chosen bar");
            expectEquals(clipCount(t, 0), 1);
            if (clipCount(t, 0) == 1)
            {
                auto* c = mainClip(t);
                expectWithinAbsoluteError(c->getStartPosition(), 2.0, 1.0e-3);
                expectGreaterThan(c->getFileOffset(), 0.8, "the breath before the bar is in the file");
                expectGapless(c->getFile());
                expectInPlace(c);
            }
        }
        beginTest("a slow device: the voice is moved back by the reported delay");
        FlowDevice::get().latencyIn = 960;
        FlowDevice::get().latencyOut = 1440;
        {
            App app;
            create(app, projectPath("Latency"));
            const double comp = 2400.0 / kSr;
            auto* t = app.addTrack();
            app.arm(t);
            app.seek(1.0);
            app.record(0.5);
            app.pressPlay();                 // 続けて再生中の録音 (別の経路で置かれる)
            app.waitForPosition(2.0);
            app.pressRecord();
            app.waitForPosition(2.5);
            app.pressStop();
            pump(60);
            const auto c = sortedClips(t, 0);
            expectEquals((int) c.size(), 2);
            for (auto* clip : c) expectInPlace(clip, comp);
        }
    }
};
static FlowTiming flowTiming;

// ── 録音ファイルの用意に時間がかかるディスク ──
struct FlowSlowDisk : FlowTest
{
    FlowSlowDisk() : FlowTest("slow disk") {}
    void runTest() override
    {
        App app;
        create(app, projectPath("Slow"));
        auto* a = app.addTrack();
        auto* b = app.addTrack(true);
        app.arm(a); app.arm(b);
        auto& folder = FLOW_GET(app.mc, recordingMgr).getAudioFolder;
        folder = [normal = folder] { juce::Thread::sleep(60); return normal(); };   // 1 ファイルごとに 60 ms

        beginTest("recording from a stop: nothing is lost at the start, on any track");
        app.seek(1.0);
        app.record(0.4);
        for (auto* t : { a, b })
        {
            expectEquals(clipCount(t, 0), 1);
            expectStartsAt(mainClip(t), 1.0);
            expectInPlace(mainClip(t));
        }

        beginTest("Q: the new take also starts with the very first sound");
        app.seek(3.0);
        app.pressRecord();
        app.waitForPosition(3.2);
        app.press('q', 0, 'q');
        expect(app.recording(), "recording again");
        app.waitForPosition(3.3);
        app.pressStop();
        pump(60);
        for (auto* t : { a, b })
        {
            const auto c = sortedClips(t, 0);
            expectEquals((int) c.size(), 2);
            if (c.size() == 2) expectStartsAt(c[1], 3.0);
        }

        beginTest("count-in: the whole lead-in is in the file");
        app.toolbar().onBpmChanged(240.0);   // 1 小節 = 1 秒
        app.toolbar().onCountInChanged(1);
        app.seek(6.0);
        app.pressRecord();
        app.waitForPosition(6.2);
        app.pressStop();
        pump(60);
        app.toolbar().onCountInChanged(0);
        for (auto* t : { a, b })
        {
            const auto c = sortedClips(t, 0);
            expectEquals((int) c.size(), 3);
            if (c.size() != 3) continue;
            expectStartsAt(c[2], 6.0);
            expectWithinAbsoluteError(c[2]->getFileOffset(), 1.0, 1.0e-6, "one full bar before the clip");
        }

        beginTest("loop recording: the first take starts with the very first sound");
        app.timeline().getRuler().onSetLoopRange(8.0, 8.6);
        app.toolbar().onLoopToggle(true);
        app.seek(8.0);
        app.pressRecord();
        expect(waitFor([&] { return app.engine().getLoopWrapCount() >= 1 && app.pos() > 8.3 && app.pos() < 8.55; }), "looped once");
        app.pressStop();
        pump(100);
        for (auto* t : { a, b })
        {
            int takes = 0;
            for (int li = 1; li < t->getLaneCount(); ++li)
                for (auto* c : sortedClips(t, li))
                    if (c->getStartPosition() > 7.0)
                    {
                        ++takes;
                        expectInPlace(c);
                        if (c->getFileOffset() < 1.0e-6)
                        {
                            expectStartsAt(c, 8.0);
                            expectWithinAbsoluteError(c->getDuration(), 0.6, 1.0e-6, "the first take is complete");
                        }
                    }
            expectEquals(takes, 2);
        }
    }
};
static FlowSlowDisk flowSlowDisk;

// ── 取り込み・別名で保存・フォルダの移動 ──
struct FlowFiles : FlowTest
{
    FlowFiles() : FlowTest("importing and moving projects") {}
    void runTest() override
    {
        const auto src = root.getChildFile("Downloads");
        const auto backing = src.getChildFile("backing.wav"), harmony = src.getChildFile("harmony.wav");
        writeTone(backing, 1.5);
        writeTone(harmony, 1.0, 660.0);
        const auto f = projectPath("Files");
        auto allInside = [this](App& app, const juce::File& project)
        {
            int n = 0;
            app.tracks().forEachAudioClip([&](AudioClip& c)
            {
                ++n;
                expect(c.getFile().existsAsFile() && c.getFile().isAChildOf(project.getParentDirectory().getChildFile("Audio")),
                       "audio is inside the project");
                return true;
            });
            return n;
        };

        beginTest("import copies the audio, undo and redo work, the originals can be deleted");
        {
            App app;
            create(app, f);
            app.timeline().onImportAudioFiles({ backing, harmony }, 0.0, -1);
            expectEquals(app.tracks().getTrackCount(), 2, "one track per file");
            expectEquals(allInside(app, f), 2);
            app.pressUndo();
            expectEquals(app.tracks().getTrackCount(), 0, "one undo removes the import");
            app.pressRedo();
            expectEquals(app.tracks().getTrackCount(), 2);
            src.deleteRecursively();
            expectAudible(app, 0.1);
            app.pressSave();
        }

        beginTest("save as: the copy does not depend on the original folder");
        const auto copy = projectPath("Copy");
        {
            App app;
            app.mc.openExistingProject(f);
            auto* t = app.addTrack();
            app.arm(t);
            app.record(0.4);
            expect(app.saveTo(copy), "saved as");
            expect(app.projectFile() == copy && ! app.dirty());
            expectEquals(allInside(app, copy), 4);
            app.pressUndo();                       // 前のフォルダのファイルに戻ってから
            app.pressRedo();
            app.pressSave();                       // 保存すると、もう一度取り込まれる
            expectEquals(allInside(app, copy), 4, "still inside after undo and save");
        }
        {
            App app;
            app.mc.openExistingProject(f);
            expectNoDialog("the original is still complete");
            expectEquals(app.tracks().getTrackCount(), 2, "the original is unchanged");
        }
        f.getParentDirectory().deleteRecursively();

        beginTest("a renamed / moved project folder still opens");
        const auto moved = root.getChildFile("Moved");
        expect(copy.getParentDirectory().moveFileTo(moved));
        const auto movedFile = moved.getChildFile("Copy.uta");
        {
            App app;
            expect(app.mc.openExistingProject(movedFile));
            expectNoDialog("no missing files after moving");
            expectEquals(app.tracks().getTrackCount(), 3);
            expectEquals(allInside(app, movedFile), 4);
            expectAudible(app, 0.1);
        }

        beginTest("missing audio: says so, keeps the clip, works again once the file is back");
        const auto wav = moved.getChildFile("Audio").getChildFile("backing.wav");
        const auto away = root.getChildFile("away.wav");
        expect(wav.moveFileTo(away));
        {
            App app;
            answering({ { "欠損ファイル", "OK" } }, [&] { app.mc.openExistingProject(movedFile); });
            expectEquals(clipCount(app.tracks().getTrack(0), 0), 1, "clip kept");
            draw(app);
            app.pressSave();
        }
        expect(away.moveFileTo(wav));
        {
            App app;
            app.mc.openExistingProject(movedFile);
            expectNoDialog("file is back");
            expectAudible(app, 0.1);
        }
    }
};
static FlowFiles flowFiles;

// ── うまくいかない時 ──
struct FlowFailures : FlowTest
{
    FlowFailures() : FlowTest("failures") {}
    void runTest() override
    {
        const auto f = projectPath("Fail");
        App app;
        create(app, f);
        auto* t = recordedTrack(app, 0.4);
        app.pressSave();

        beginTest("an unreadable file does not throw away the open project");
        const auto broken = root.getChildFile("broken.uta");
        broken.replaceWithText("<UtawaveProject version=\"1\"><Tracks><Tra");
        answering({ { "読み込み失敗", "OK" } }, [&] { expect(! app.mc.openExistingProject(broken)); });
        expect(app.projectFile() == f && app.tracks().indexOf(t) == 0 && clipCount(t, 0) == 1, "project still open");
        expect(app.undo().canUndo(), "undo still reaches the earlier edits");

       #if JUCE_MAC
        beginTest("save failure: says so, stays unsaved, the old file is intact");
        const auto before = f.loadFileAsString();
        app.addTrack();
        const auto dir = f.getParentDirectory();
        expect(chmod(dir.getFullPathName().toRawUTF8(), 0555) == 0);
        answering({ { "保存失敗", "OK" } }, [&] { app.pressSave(); });
        expect(app.dirty(), "still needs saving");
        int closed = 0;
        answering({ { "変更を保存しますか?", "保存" }, { "保存失敗", "OK" } },
                  [&] { app.mc.confirmCloseIfDirty([&] { ++closed; }); });
        expectEquals(closed, 0, "does not close when saving failed");
        expect(f.loadFileAsString() == before, "old file intact");
        chmod(dir.getFullPathName().toRawUTF8(), 0755);
        app.pressSave();
        expect(! app.dirty(), "saves once the folder is writable");
        expectNoDialog("after saving again");

        beginTest("recording file cannot be created: says which track, nothing keeps recording");
        const auto audio = dir.getChildFile("Audio");
        app.arm(t);
        app.seek(1.0);
        chmod(audio.getFullPathName().toRawUTF8(), 0555);
        answering({ { "録音を開始できないトラックがあります", "OK" } }, [&] { app.pressRecord(); });
        expect(! app.recording());
        chmod(audio.getFullPathName().toRawUTF8(), 0755);
        app.pressStop();
        expectEquals(clipCount(t, 0), 1, "earlier take untouched");
        app.arm(t, false);
       #endif

        beginTest("the device stops answering while recording: stops, tells, keeps the take");
        app.arm(t);
        app.seek(2.0);
        app.pressRecord();
        app.waitForPosition(2.4);
        answering({ { "オーディオ機器が停止しました", "OK" } }, [] { FlowDevice::get().hang = true; });
        FlowDevice::get().hang = false;
        expect(! app.recording() && ! app.playing());
        expectEquals(clipCount(t, 0), 2, "take kept");
        if (clipCount(t, 0) == 2) { auto* c = sortedClips(t, 0)[1]; expectGapless(c->getFile()); expectInPlace(c); }

        beginTest("another device takes over while recording: stops, tells, keeps the take");
        app.seek(4.0);
        app.pressRecord();
        app.waitForPosition(4.4);
        auto setup = app.engine().getDeviceManager().getAudioDeviceSetup();
        setup.inputDeviceName = setup.outputDeviceName = "Flow Device B";
        answering({ { "オーディオ機器が停止しました", "OK" } },
                  [&] { app.engine().getDeviceManager().setAudioDeviceSetup(setup, true); });
        expect(! app.recording());
        expectEquals(clipCount(t, 0), 3, "take kept");

        beginTest("records normally on the new device");
        app.seek(6.0);
        app.record(0.4);
        const auto c = sortedClips(t, 0);
        expectEquals((int) c.size(), 4);
        if (c.size() == 4) { expectGapless(c[3]->getFile()); expectInPlace(c[3]); }
    }
};
static FlowFailures flowFailures;

#if JUCE_MAC
// ── 録音中にディスクへ書けなくなった時 ──
struct FlowDiskFull : FlowTest
{
    FlowDiskFull() : FlowTest("disk full") {}
    void runTest() override
    {
        App app;
        create(app, projectPath("Full"));
        auto* t = recordedTrack(app, 0.4);
        app.arm(t);

        beginTest("the disk stops accepting data while recording: stops, tells once, keeps what was written");
        app.seek(1.0);
        rlimit old {};
        getrlimit(RLIMIT_FSIZE, &old);
        signal(SIGXFSZ, SIG_IGN);
        answering({ { "録音データに問題があります", "OK", [&] { pump(1500); } } }, [&]   // しばらく放置しても増えない
        {
            auto small = old;
            small.rlim_cur = 400 * 1024;   // 1 ファイルがこれを超えると書き込みが失敗する (約 2 秒ぶん)
            setrlimit(RLIMIT_FSIZE, &small);
            app.pressRecord();
        });
        setrlimit(RLIMIT_FSIZE, &old);
        expect(! app.recording() && ! app.playing(), "stopped");
        expectEquals(clipCount(t, 0), 2, "what was written is kept, once");
        app.pressUndo();
        expectEquals(clipCount(t, 0), 1, "one undo removes it");
    }
};
static FlowDiskFull flowDiskFull;
#endif

// この環境に無いプラグインが入った曲
struct MissingPlugin : public juce::AudioPluginInstance
{
    MissingPlugin() : AudioPluginInstance(BusesProperties().withInput("In", juce::AudioChannelSet::stereo()).withOutput("Out", juce::AudioChannelSet::stereo())) {}
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override {}
    const juce::String getName() const override { return "Not Installed"; }
    void prepareToPlay(double, int) override {}
    void releaseResources() override {}
    double getTailLengthSeconds() const override { return 0.0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock& mb) override { mb.append("knobs", 5); }
    void setStateInformation(const void*, int) override {}
    void fillInPluginDescription(juce::PluginDescription& d) const override { d.name = "Not Installed"; d.pluginFormatName = "VST3"; }
};

struct FlowMissingPlugin : FlowTest
{
    FlowMissingPlugin() : FlowTest("missing plug-in") {}
    void runTest() override
    {
        const auto f = projectPath("Missing");
        {
            App app;
            create(app, f);
            app.addTrack()->getPluginChain().addPlugin(std::make_unique<MissingPlugin>());
            app.engine().getMasterChain().addPlugin(std::make_unique<MissingPlugin>());
            expect(app.saveTo(f));
        }
        beginTest("opening the song tells once, and the app keeps running after closing the message");
        for (int round = 0; round < 2; ++round)   // 2 回目 = 使えないまま保存し直した曲
        {
            App app;
            answering({ { u8"読み込めなかったプラグイン", "OK", [] { pump(150); } } }, [&] { app.mc.openExistingProject(f); });
            pump(150);
            draw(app);
            expect(app.saveTo(f), "save");
            expect(f.loadFileAsString().contains("Not Installed"), "the settings stay in the song");
        }

        beginTest("saving before the plug-ins have been looked up also works");
        App app;
        answering({ { u8"読み込めなかったプラグイン", "OK", [] { pump(150); } } }, [&]
        {
            app.mc.openExistingProject(f);
            expect(app.saveTo(f), "save right after opening");
        });
        expect(f.loadFileAsString().contains("Not Installed"));
    }
};
static FlowMissingPlugin flowMissingPlugin;

struct FlowMonitorAcrossSongs : FlowTest
{
    FlowMonitorAcrossSongs() : FlowTest("input monitor across songs") {}
    float heard()   // 止めている時に出ている音 (= 入力モニターの返し)
    {
        pump(100);   // 切り替えのつなぎが終わるのを待つ
        FlowDevice::get().takeOutputPeak();
        pump(300);
        return FlowDevice::get().takeOutputPeak();
    }
    void runTest() override
    {
        const auto on = projectPath("On"), off = projectPath("Off");
        App app;
        create(app, off);
        app.addTrack();
        expect(app.saveTo(off));
        create(app, on);
        app.addTrack()->setInputMonitor(true);
        app.headers().onTrackChanged();
        expect(app.saveTo(on));
        expectGreaterThan(heard(), 0.0f, "monitoring");

        beginTest("what is heard follows the I button of the song that is open");
        app.mc.openExistingProject(off);
        expectEquals(heard(), 0.0f, "not lit: silent");
        app.mc.openExistingProject(on);
        expect(app.tracks().getTrack(0)->isInputMonitor());
        expectGreaterThan(heard(), 0.0f, "lit: heard without touching anything");
        create(app, projectPath("New"));
        app.addTrack();
        expectEquals(heard(), 0.0f, "a new song starts silent");
    }
};
static FlowMonitorAcrossSongs flowMonitorAcrossSongs;

// ── 再生・録音中のプロジェクトの切り替え ──
struct FlowSwitch : FlowTest
{
    FlowSwitch() : FlowTest("switching projects") {}
    void runTest() override
    {
        const auto one = projectPath("One"), two = projectPath("Two");
        App app;
        create(app, one);
        recordedTrack(app, 0.6);
        app.settings().masterGainDb = 0.0f;
        app.pressSave();
        create(app, two);
        expectEquals(app.tracks().getTrackCount(), 0, "a new project starts empty");
        expect(! app.undo().canUndo(), "undo cannot reach the previous project");
        app.addTrack();
        app.addTrack();
        app.pressSave();

        beginTest("switching back and forth while playing");
        for (int i = 0; i < 4; ++i)
        {
            const bool first = i % 2 == 0;
            app.pressPlay();
            pump(80);
            expect(app.mc.openExistingProject(first ? one : two));
            expect(! app.playing() && ! app.recording(), "stopped");
            expectEquals(app.tracks().getTrackCount(), first ? 1 : 2);
            expect(! app.dirty());
            draw(app);
        }
        expectNoDialog("while switching");

        beginTest("recording goes into the project that is open now");
        auto* t = app.tracks().getTrack(0);
        app.arm(t);
        app.record(0.4);
        expectEquals(clipCount(t, 0), 1);
        if (clipCount(t, 0) == 1)
            expect(fileOf(mainClip(t)).isAChildOf(two.getParentDirectory()), "in the right folder");
    }
};
static FlowSwitch flowSwitch;
