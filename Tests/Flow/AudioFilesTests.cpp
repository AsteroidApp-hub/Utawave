// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 曲の音声ファイルをまとめて扱う機能のテスト: サンプリングレートの食い違いの案内と変換 / 使われていない音声の整理。
// どちらも利用者の録音を失いかねない所なので、「残るべきものが残る」ことを中心に見る。

#include "FlowCommon.h"
#include "../../Source/Project/UnusedAudioFiles.h"

namespace peek
{
    FLOW_EXPOSE(statusBar,        StatusBar MainComponent::*)
    FLOW_EXPOSE(menuItemSelected, void (MainComponent::*)(int, int))
}

class AudioFilesTests : public FlowTest
{
public:
    AudioFilesTests(const char* name, void (AudioFilesTests::*what)()) : FlowTest(name), run(what) {}
    void runTest() override { (this->*run)(); }

    static std::vector<std::unique_ptr<AudioFilesTests>> all()
    {
        std::vector<std::unique_ptr<AudioFilesTests>> v;
        v.push_back(std::make_unique<AudioFilesTests>("sample rate of the files", &AudioFilesTests::testSampleRates));
        v.push_back(std::make_unique<AudioFilesTests>("unused audio files", &AudioFilesTests::testCleanUp));
        return v;
    }

private:
    void (AudioFilesTests::*run)();
    juce::File file;
    juce::File audio(const juce::String& name) { return file.getParentDirectory().getChildFile("Audio").getChildFile(name); }

    // 上に上がる回数を数えて高さ (Hz) を測る
    static double pitchOf(const juce::File& f, double sr)
    {
        const auto b = readWav(f);
        int first = -1, last = -1, n = 0;
        for (int i = 1; i < b.getNumSamples(); ++i)
            if (b.getSample(0, i - 1) <= 0.0f && b.getSample(0, i) > 0.0f) { if (first < 0) first = i; else ++n; last = i; }
        return n > 0 ? n * sr / (last - first) : 0.0;
    }
    static double rateOf(const juce::File& f)
    {
        juce::AudioFormatManager fmt; fmt.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> r(fmt.createReaderFor(f));
        return r != nullptr ? r->sampleRate : 0.0;
    }

    // ── サンプリングレート ──
    void testSampleRates()
    {
        const char* title = u8"サンプリングレートが一致していません"; const char* convert = u8"48000 Hz に変換"; const char* keep = u8"変換しない";
        file = projectPath("Rates");
        juce::String saved;
        {
            // 44.1kHz の音声を使う曲: 2 本 (1 つは分けて使う + テイク) と、48kHz の 1 本
            App a; create(a, file);
            writeTone(audio("a.wav"), 4.0, 440.0, 44100.0); writeTone(audio("b.wav"), 4.0, 660.0, 44100.0); writeTone(audio("c.wav"), 4.0, 880.0);
            auto* t = a.addTrack();
            t->addClipToLane0(audio("a.wav"), 0.0, 1.5); t->addClipToLane0(audio("a.wav"), 2.0, 1.5)->setFileOffset(2.0);
            t->ensureLane(1)->addClip(audio("b.wav"), 0.5, 2.0, t->getFormatManager(), t->getThumbnailCache());
            a.addTrack()->addClipToLane0(audio("c.wav"), 0.0, 2.0);
            a.saveTo(file); saved = songState(file);
        }
        const auto files = [&] { return audio("x").getParentDirectory().findChildFiles(juce::File::findFiles, false, "*.wav").size(); };

        beginTest("rates: a device that can follow the files is switched, nothing to ask");
        {
            App a;
            // 48kHz の 1 本だけが合わないので案内は出るが、機器は多い方 (44.1kHz) に合う
            answering({ { title, u8"変換しない" } }, [&] { a.mc.openExistingProject(file); });
            expectEquals(a.settings().projectSampleRate, 44100.0);
            expect(! a.dirty() && files() == 3);
        }

        FlowDevice::get().onlyRate = 48000;
        beginTest("rates: refusing keeps everything and is not asked again");
        {
            App a;
            answering({ { title, keep } }, [&] { a.mc.openExistingProject(file); });
            expectEquals(a.settings().projectSampleRate, kSr); expect(! a.dirty(), "opened, not changed"); expectEquals(files(), 3);
            a.pressSave(); expectEquals(firstDifference(saved, songState(file)), juce::String());
            // 下の表示を押すと、もう一度案内が出る
            answering({ { title, keep } }, [&] { FLOW_GET(a.mc, statusBar).onSampleRateClicked(); });
        }

        beginTest("rates: converting makes copies, keeps the originals, one undo");
        {
            App a;
            answering({ { title, convert } }, [&] { a.mc.openExistingProject(file); }); settle();
            auto* t = a.tracks().getTrack(0); const auto clips = sortedClips(t, 0);
            expectEquals(files(), 5, "two new files"); expect(audio("a.wav").existsAsFile() && audio("b.wav").existsAsFile());
            if (clips.size() != 2) { expect(false, "clips"); return; }
            expectEquals(clips[0]->getFile().getFileName(), juce::String("a_48000Hz.wav")); expect(clips[0]->getFile() == clips[1]->getFile(), "both parts use the same copy");
            expect(clips[1]->getStartPosition() == 2.0 && clips[1]->getFileOffset() == 2.0 && clips[1]->getDuration() == 1.5, "position unchanged");
            expectEquals(t->getLane(1)->clips[0]->getFile().getFileName(), juce::String("b_48000Hz.wav"), "takes too");
            expectEquals(fileOf(mainClip(a.tracks().getTrack(1))).getFileName(), juce::String("c.wav"), "the matching file is left alone");
            for (auto& f : { std::pair<const char*, double> { "a_48000Hz.wav", 440.0 }, { "b_48000Hz.wav", 660.0 } })
            {
                expectEquals(rateOf(audio(f.first)), kSr); expectWithinAbsoluteError(pitchOf(audio(f.first), kSr), f.second, 0.5, "same pitch");
                expectWithinAbsoluteError((double) readWav(audio(f.first)).getNumSamples() / kSr, 4.0, 0.001, "same length");
            }
            expect(a.dirty()); expectAudible(a, 0.0);
            // 変換後はもう食い違わない
            FLOW_GET(a.mc, statusBar).onSampleRateClicked(); settle(); expectNoDialog("after converting");
            a.saveTo(file); const auto after = songState(file);
            a.pressUndo(); a.saveTo(file); expectEquals(firstDifference(saved, songState(file)), juce::String(), "undo");
            a.pressRedo(); a.saveTo(file); expectEquals(firstDifference(after, songState(file)), juce::String(), "redo");
            a.pressUndo(); a.saveTo(file);
        }

        beginTest("rates: converting again does not overwrite an earlier copy");
        const auto old = readWav(audio("a_48000Hz.wav")).getNumSamples(); const auto oldTime = audio("a_48000Hz.wav").getLastModificationTime();
        {
            App a;
            answering({ { title, convert } }, [&] { a.mc.openExistingProject(file); }); settle();
            expect(mainClip(a.tracks().getTrack(0)) != nullptr && fileOf(mainClip(a.tracks().getTrack(0))) != audio("a_48000Hz.wav"));
            expect(readWav(audio("a_48000Hz.wav")).getNumSamples() == old && audio("a_48000Hz.wav").getLastModificationTime() == oldTime);
            expectEquals(files(), 7);
        }

        beginTest("rates: stopping halfway leaves the song and the folder as they were");
        writeTone(audio("a.wav"), 240.0, 440.0, 44100.0); writeTone(audio("b.wav"), 240.0, 660.0, 44100.0);
        {
            App a;
            answering({ { title, convert }, { u8"サンプリングレートを変換中...", "Cancel" } }, [&] { a.mc.openExistingProject(file); }); settle();
            expectEquals(files(), 7, "no leftovers"); expect(! a.dirty());
            expectEquals(fileOf(mainClip(a.tracks().getTrack(0))).getFileName(), juce::String("a.wav"));
        }

        beginTest("rates: key-changed and stretched clips keep the link to the original sound");
        file = projectPath("RatesKey");
        FlowDevice::get().onlyRate = 0;
        {
            App a; create(a, file);
            const double up2 = 440.0 * std::pow(2.0, 2.0 / 12.0);
            writeTone(audio("a.wav"), 3.0, 440.0, 44100.0); writeTone(audio("a_pitch+2.wav"), 3.0, up2, 44100.0);
            writeTone(audio("s.wav"), 3.0, 330.0, 44100.0); writeTone(audio("s_st15000_0_1.wav"), 4.5, 330.0, 44100.0);
            auto* t = a.addTrack();
            t->addClipToLane0(audio("a_pitch+2.wav"), 0.0, 2.0);   // 元の a.wav はどのクリップも使っていない
            ClipStretch st; st.ratio = 1.5; st.source = audio("s.wav");
            t->addClipToLane0(audio("s_st15000_0_1.wav"), 3.0, 3.0)->setStretch(st);
            a.saveTo(file);
        }
        FlowDevice::get().onlyRate = 48000;
        {
            App a;
            answering({ { title, convert } }, [&] { a.mc.openExistingProject(file); }); settle();
            const auto clips = sortedClips(a.tracks().getTrack(0), 0);
            if (clips.size() != 2) { expect(false, "clips"); return; }
            const auto used = clips[0]->getFile();
            expectEquals(used.getFileName(), juce::String("a_48000Hz_pitch+2.wav"));
            double semitones = 0.0;
            const auto original = TimelineView::findPitchOriginal(used, semitones);
            expectEquals(original.getFileName(), juce::String("a_48000Hz.wav")); expectEquals(semitones, 2.0);
            expectEquals(rateOf(original), kSr, "going back to the original key does not bring the old rate back");
            expectWithinAbsoluteError(pitchOf(original, kSr), 440.0, 0.5); expectEquals(rateOf(used), kSr);
            const auto source = clips[1]->getStretch().source;
            expectEquals(source.getFileName(), juce::String("s_48000Hz.wav")); expectEquals(rateOf(source), kSr);
            expectEquals(clips[1]->getStretch().ratio, 1.5);
            // 整理の対象にも元の音は入らない
            const auto all = audio("x").getParentDirectory().findChildFiles(juce::File::findFiles, false);
            expect(! UnusedAudioFiles::find(all, { used, clips[1]->getFile(), source }).contains(original), "kept by the clean-up");
            a.pressUndo(); expectEquals(sortedClips(a.tracks().getTrack(0), 0)[0]->getFile().getFileName(), juce::String("a_pitch+2.wav"), "undo");
        }
        FlowDevice::get().onlyRate = 0;
    }

    // ── 使われていない音声の整理 ──
    void testCleanUp()
    {
        // ゴミ箱の代わりに作業フォルダの中へ移す (利用者のゴミ箱を汚さない)
        const auto bin = root.getChildFile("Bin"); bin.createDirectory();
        juce::String refuse;
        const juce::ScopedValueSetter<std::function<bool(const juce::File&)>> swap(UnusedAudioFiles::trashMover(),
            [bin, &refuse](const juce::File& f) { return f.getFileName() != refuse && f.moveFileTo(bin.getChildFile(f.getFileName())); });
        const auto moved = [&] { juce::StringArray v; for (auto& f : bin.findChildFiles(juce::File::findFiles, false)) v.add(f.getFileName()); v.sort(false); return v.joinIntoString(" "); };
        const char* title = u8"使われていない音声ファイルを整理"; const char* yes = u8"ゴミ箱へ移す";

        file = projectPath("CleanUp");
        App a; create(a, file);
        const auto choose = [&] { FLOW_GET(a.mc, menuItemSelected)(12, 0); };
        const auto put = [&](std::initializer_list<const char*> names) { for (auto* n : names) writeTone(audio(n), 2.0); };
        auto* t = a.addTrack();
        const auto pick = [&](double sec)   // 1 本目のトラックの、この時刻にあるクリップを選ぶ
        {
            auto& tv = a.timeline(); tv.setSelectionRange(0.0, 0.0, false);
            clickAt(tv, { (int) (sec * tv.getHorizontalZoom() * 2.0 - tv.getScrollX()), tv.getRuler().getDesiredHeight() + t->getLaneTop(0) + t->getLaneRowHeight(0) * 3 / 4 });
        };

        beginTest("clean up: nothing to do");
        answering({ { title, "OK" } }, choose); expectEquals(moved(), juce::String());

        beginTest("clean up: only what nothing uses");
        a.timeline().setHorizontalZoom(40.0);
        put({ "main.wav", "take.wav", "stretched.wav", "source.wav", "key.wav", "key_pitch+2.wav", "copied.wav", "sibling.wav", "saved.wav", "old1.wav", "old2.wav" });
        audio("memo.txt").replaceWithText("not audio");
        t->addClipToLane0(audio("main.wav"), 0.0, 1.0);
        t->ensureLane(1)->addClip(audio("take.wav"), 0.0, 1.0, t->getFormatManager(), t->getThumbnailCache());
        auto* st = t->addClipToLane0(audio("stretched.wav"), 2.0, 1.0); ClipStretch s; s.ratio = 1.5; s.source = audio("source.wav"); st->setStretch(s);
        t->addClipToLane0(audio("key_pitch+2.wav"), 4.0, 1.0);
        // コピーしただけで、クリップはもう無い
        t->addClipToLane0(audio("copied.wav"), 6.0, 1.0); a.timeline().refresh();
        pick(6.5); a.press('c', juce::ModifierKeys::commandModifier); a.press(juce::KeyPress::deleteKey);
        expectEquals(clipCount(t, 0), 3, "the copied clip is gone from the track");
        // 保存した曲では使っているが、今は消してある (保存せずに閉じると、また必要になる)
        t->addClipToLane0(audio("saved.wav"), 6.0, 1.0); a.saveTo(file);
        a.timeline().refresh(); pick(6.5); a.press(juce::KeyPress::deleteKey); expectEquals(clipCount(t, 0), 3);
        // 同じフォルダの別の曲が使っている
        const auto sibling = file.getSiblingFile("Sibling.uta");
        sibling.replaceWithText("<UtawaveProject version=\"1\"><Tracks><Track><Lanes><Lane><Clip file=\"Audio/sibling.wav\" start=\"0\" duration=\"1\"/></Lane></Lanes></Track></Tracks></UtawaveProject>");
        answering({ { title, u8"キャンセル" } }, choose); expectEquals(moved(), juce::String(), "cancelled");
        answering({ { title, yes }, { title, "OK" } }, choose);
        expectEquals(moved(), juce::String("old1.wav old2.wav"));
        for (auto* n : { "main.wav", "take.wav", "stretched.wav", "source.wav", "key.wav", "key_pitch+2.wav", "copied.wav", "sibling.wav", "saved.wav", "memo.txt" }) expect(audio(n).existsAsFile(), juce::String(n) + " stays");
        expect(! a.undo().canUndo(), "the history is cleared: undo must not bring back a clip without its sound");
        expectAudible(a, 0.0);

        beginTest("clean up: after saving, the deleted clip's sound is unused");
        a.saveTo(file); put({ "stuck.wav" }); refuse = "stuck.wav";
        answering({ { title, yes }, { title, "OK" } }, choose);
        expect(moved().contains("saved.wav") && ! moved().contains("stuck.wav"), moved()); expect(audio("stuck.wav").existsAsFile(), "a file that cannot be moved is left");
        refuse = {};

        beginTest("clean up: while playing it stops first, while recording it does nothing");
        a.seek(0.0); a.pressPlay(); expect(waitFor([&] { return a.playing(); }));
        answering({ { title, yes }, { title, "OK" } }, choose); expect(! a.playing()); expect(moved().contains("stuck.wav"));
        put({ "late.wav" }); a.arm(t); a.pressRecord(); expect(waitFor([&] { return a.recording(); }));
        choose(); settle(); expectNoDialog("while recording"); expect(audio("late.wav").existsAsFile());
        a.pressStop(); expect(waitFor([&] { return ! a.recording(); }));

        beginTest("clean up: a fresh recording and its take stay");
        const auto rec = fileOf(sortedClips(t, 0).empty() ? nullptr : sortedClips(t, 0).front());
        answering({ { title, yes }, { title, "OK" } }, choose);
        expect(rec.existsAsFile() && moved().contains("late.wav"));
        a.tracks().forEachAudioClip([&](AudioClip& k) { expect(k.getFile().existsAsFile(), k.getFile().getFileName() + " is still there"); return true; });
    }
};
static const auto audioFilesTests = AudioFilesTests::all();
