// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 書き出しの流れのテスト: Cmd+E → 書き出しの画面で選ぶ → 書き出し → できたファイルの中身と案内。
// 各トラックは「ずっと同じ高さの音」で、高さを 1, 2, 4… 倍にしてある。混ざった音の高さを見れば、どのトラックが
// どの音量で入ったかが分かる。期待する高さは、画面で選んだ内容からこのテストの中で別に計算する。
//   UTAWAVE_EXPORT_SEEDS=開始,個数   でたらめな書き出しの種を変える

#include "FlowCommon.h"
#include "../RandomSong.h"
#include "../../Source/Export/ExportDialog.h"

namespace peek
{
    template <typename Tag, typename Tag::type Member>
    struct ExposeExport { friend typename Tag::type access(Tag) { return Member; } };
   #define EXPORT_EXPOSE(name, ...) \
    struct Export##name##Tag { using type = __VA_ARGS__ ExportDialog::*; friend type access(Export##name##Tag); }; \
    template struct ExposeExport<Export##name##Tag, &ExportDialog::name>;

    EXPORT_EXPOSE(rangeProjectBtn, juce::TextButton)
    EXPORT_EXPOSE(rangeRulerBtn,   juce::TextButton)
    EXPORT_EXPOSE(rangeBarsBtn,    juce::TextButton)
    EXPORT_EXPOSE(barStartEditor,  juce::TextEditor)
    EXPORT_EXPOSE(barEndEditor,    juce::TextEditor)
    EXPORT_EXPOSE(aiffBtn,         juce::TextButton)
    EXPORT_EXPOSE(mp3Btn,          juce::TextButton)
    EXPORT_EXPOSE(sampleRateBox,   juce::ComboBox)
    EXPORT_EXPOSE(bitDepthBox,     juce::ComboBox)
    EXPORT_EXPOSE(autoRenameBtn,   juce::ToggleButton)
    EXPORT_EXPOSE(revealAfterBtn,  juce::ToggleButton)
    EXPORT_EXPOSE(modeTrackBtn,    juce::TextButton)
    EXPORT_EXPOSE(nameEditor,      juce::TextEditor)
    EXPORT_EXPOSE(mixMonoBtn,      juce::TextButton)
    EXPORT_EXPOSE(mixStereoBtn,    juce::TextButton)
    EXPORT_EXPOSE(trackList,       ExportTrackList)
    EXPORT_EXPOSE(folderEditor,    juce::TextEditor)
    EXPORT_EXPOSE(exportBtn,       juce::TextButton)
    EXPORT_EXPOSE(cancelBtn,       juce::TextButton)
    EXPORT_EXPOSE(resetBtn,        juce::TextButton)
}
#define EXPORT_GET(d, name) ((d).*access(peek::Export##name##Tag{}))

namespace
{

constexpr const char* kProgress = u8"書き出し中...";
constexpr const char* kNothing  = u8"書き出し対象なし";
constexpr const char* kFailed   = u8"書き出し失敗";

void press(juce::Button& b) { b.setToggleState(true, juce::sendNotificationSync); }

void writeLevel(const juce::File& f, double secs, float level)
{
    f.getParentDirectory().createDirectory();
    f.deleteFile();
    juce::AudioBuffer<float> b(1, juce::roundToInt(secs * kSr));
    juce::FloatVectorOperations::fill(b.getWritePointer(0), level, b.getNumSamples());
    std::unique_ptr<juce::OutputStream> os = std::make_unique<juce::FileOutputStream>(f);
    juce::WavAudioFormat wav;
    auto w = wav.createWriterFor(os, juce::AudioFormatWriterOptions{}.withSampleRate(kSr).withNumChannels(1).withBitsPerSample(32)
                                         .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
    w->writeFromAudioSampleBuffer(b, 0, b.getNumSamples());
}

struct Info { double rate { 0.0 }; int channels { 0 }, bits { 0 }; bool isFloat { false }; juce::int64 length { 0 }; };
Info infoOf(const juce::File& f)
{
    juce::AudioFormatManager fmt; fmt.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r(fmt.createReaderFor(f));
    return r == nullptr ? Info{} : Info { r->sampleRate, (int) r->numChannels, (int) r->bitsPerSample, r->usesFloatingPointData, r->lengthInSamples };
}

// t 秒のあたり (前後 20ms) の高さの平均。ディザの細かな揺れは平均で消える
double levelAt(const juce::AudioBuffer<float>& b, int ch, double t, double rate)
{
    const int from = juce::jmax(0, (int) ((t - 0.02) * rate)), to = juce::jmin(b.getNumSamples(), (int) ((t + 0.02) * rate));
    double sum = 0.0;
    for (int i = from; i < to; ++i) sum += b.getSample(ch, i);
    return to > from ? sum / (to - from) : 0.0;
}

struct Clip { double start, length; };
struct Voice   // 1 トラック
{
    Track* track { nullptr };
    double level { 0.0 };
    std::vector<Clip> clips;
    double at(double t) const { for (auto& c : clips) if (t >= c.start && t < c.start + c.length) return level; return 0.0; }
};
double gainOf(Track* t)  { return juce::Decibels::decibelsToGain((double) t->getVolume()); }
double leftOf(Track* t)  { return juce::jmin(1.0, 1.0 - (double) t->getPan()); }
double rightOf(Track* t) { return juce::jmin(1.0, 1.0 + (double) t->getPan()); }

} // namespace

struct ExportFlow : FlowTest
{
    ExportFlow(const char* name, void (ExportFlow::*what)()) : FlowTest(name), run(what) {}
    void runTest() override { file = projectPath("Export"); out = root.getChildFile("Out"); (this->*run)(); }

    void (ExportFlow::*run)();
    juce::File file, out;

    juce::File audio(const juce::String& n) { return file.getParentDirectory().getChildFile("Audio").getChildFile(n); }

    Voice addVoice(App& a, const juce::String& name, double level, std::vector<Clip> clips)
    {
        Voice v { a.addTrack(), level, clips };
        const auto f = audio("level_" + juce::String(juce::roundToInt(level * 1000)) + ".wav");
        double longest = 0.0;
        for (auto& c : clips) longest = juce::jmax(longest, c.length);
        writeLevel(f, longest, (float) level);
        v.track->setName(name);
        v.track->setVolume(0.0f);
        for (auto& c : clips)
        {
            auto* clip = v.track->addClipToLane0(f, c.start, c.length);
            clip->setFadeInSecs(0.0f); clip->setFadeOutSecs(0.0f);
        }
        return v;
    }

    ExportDialog* openDialog(App& a)
    {
        a.press('e', juce::ModifierKeys::commandModifier);
        ExportDialog* d = nullptr;
        waitFor([&] { return (d = findInWindows<ExportDialog>()) != nullptr; }, 3000);
        if (d != nullptr)
        {
            EXPORT_GET(*d, revealAfterBtn).setToggleState(false, juce::dontSendNotification);   // Finder を開かない
            EXPORT_GET(*d, folderEditor).setText(out.getFullPathName(), juce::dontSendNotification);
        }
        return d;
    }
    // 書き出しボタンを押し、終わるまで待つ。完了の案内の文を返す (出なければ空)
    juce::String go(ExportDialog* d, bool dontShowAgain = false)
    {
        EXPORT_GET(*d, exportBtn).onClick();   // 書き出しが終わるまで戻らない
        pump(60);
        juce::String text;
        if (auto* w = findWindow(jp(u8"書き出し完了")))
        {
            if (auto* t = findPart<juce::TextEditor>(*w)) text = t->getText();
            if (dontShowAgain) if (auto* b = findButton(*w, u8"次回から表示しない")) b->setToggleState(true, juce::dontSendNotification);
            if (auto* ok = findButton(*w, "OK")) ok->onClick();
            waitFor([] { return findWindow(jp(u8"書き出し完了")) == nullptr; }, 3000);
        }
        expect(findInWindows<ExportDialog>() == nullptr, "the export window is closed");
        return text;
    }
    std::vector<juce::File> written() const
    {
        std::vector<juce::File> v;
        for (auto& f : out.findChildFiles(juce::File::findFiles, false)) v.push_back(f);
        std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.getFileName() < b.getFileName(); });
        return v;
    }
    juce::String writtenNames() const
    {
        juce::StringArray n;
        for (auto& f : written()) n.add(f.getFileName());
        return n.joinIntoString(", ");
    }

    // 書き出しの画面に見えている設定をすべて文字にする
    static juce::String shown(juce::Component& c)
    {
        juce::String t;
        if (auto* b = dynamic_cast<juce::Button*>(&c))     t << b->getButtonText() << (b->getToggleState() ? "=1" : "=0") << (b->isEnabled() ? "" : " off") << "\n";
        if (auto* b = dynamic_cast<juce::ComboBox*>(&c))   t << b->getSelectedId() << (b->isItemEnabled(32) ? "" : " no32") << "\n";
        if (auto* e = dynamic_cast<juce::TextEditor*>(&c)) t << e->getText() << "\n";
        for (auto* child : c.getChildren()) t << shown(*child);
        return t;
    }

    void testReset(App& a)
    {
        beginTest("export: reset asks first, then every setting is back to what the window opens with");
        auto* d = openDialog(a);
        expect(d != nullptr); if (d == nullptr) return;
        EXPORT_GET(*d, revealAfterBtn).setToggleState(true, juce::dontSendNotification);
        answering({ { u8"リセット", u8"リセット" } }, [&] { EXPORT_GET(*d, resetBtn).onClick(); });   // 保存先も最初の値にそろえる
        const auto opened = shown(*d);

        press(EXPORT_GET(*d, rangeBarsBtn));
        EXPORT_GET(*d, barStartEditor).setText("3"); EXPORT_GET(*d, barEndEditor).setText("2");
        EXPORT_GET(*d, bitDepthBox).setSelectedId(32, juce::sendNotificationSync);
        press(EXPORT_GET(*d, aiffBtn));   // 32bit float が選べなくなり、24bit に替わった状態から戻す
        EXPORT_GET(*d, sampleRateBox).setSelectedId(44100, juce::sendNotificationSync);
        EXPORT_GET(*d, nameEditor).setText("other"); EXPORT_GET(*d, folderEditor).setText("/other");
        press(EXPORT_GET(*d, mixMonoBtn)); press(EXPORT_GET(*d, modeTrackBtn));
        for (auto* b : { &EXPORT_GET(*d, autoRenameBtn), &EXPORT_GET(*d, revealAfterBtn) }) b->setToggleState(false, juce::sendNotificationSync);
        auto& row = EXPORT_GET(*d, trackList).getRow(0);
        press(row.post); press(row.stereo);
        EXPORT_GET(*d, trackList).tickAll(false);
        const auto changed = shown(*d);
        expect(changed != opened);

        answering({ { u8"リセット", u8"キャンセル" } }, [&] { EXPORT_GET(*d, resetBtn).onClick(); });
        expect(shown(*d) == changed, "cancel keeps the settings");
        answering({ { u8"リセット", u8"リセット" } }, [&] { EXPORT_GET(*d, resetBtn).onClick(); });
        expect(shown(*d) == opened, firstDifference(opened, shown(*d)));

        EXPORT_GET(*d, cancelBtn).onClick();
        waitFor([] { return findInWindows<ExportDialog>() == nullptr; }, 3000);
    }

    // ── 決まった場面 ──
    void testCases()
    {
        App a; create(a, file);
        auto one = addVoice(a, "Oke", 0.1, { { 0.0, 2.0 } });
        auto two = addVoice(a, "Uta", 0.2, { { 1.0, 2.0 } });
        a.saveTo(file);
        const auto before = songState(file);

        beginTest("export: the 2-mix is exactly what plays, the song is not touched");
        {
            a.pressPlay(); a.waitForPosition(0.1);
            auto* d = openDialog(a);
            expect(d != nullptr, "Cmd+E opens the export window"); if (d == nullptr) return;
            EXPORT_GET(*d, nameEditor).setText("mix.WAV", juce::dontSendNotification);
            const auto text = go(d);
            expect(! a.playing(), "playback stops");
            expectEquals(writtenNames(), juce::String("mix.wav"));
            expect(text.contains(out.getChildFile("mix.wav").getFullPathName()), "the message names the file: " + text);
            const auto i = infoOf(out.getChildFile("mix.wav"));
            expect(i.rate == kSr && i.channels == 2 && i.bits == 32 && i.length == (juce::int64) (3.0 * kSr), "as the song: 48 kHz, 32 bit, stereo, 3 s");
            const auto b = readWav(out.getChildFile("mix.wav"));
            expectWithinAbsoluteError(levelAt(b, 0, 0.5, kSr), 0.1, 1.0e-4);
            expectWithinAbsoluteError(levelAt(b, 1, 1.5, kSr), 0.3, 1.0e-4);
            expectWithinAbsoluteError(levelAt(b, 0, 2.5, kSr), 0.2, 1.0e-4);
            expect(! a.dirty(), "exporting is not a change");
            a.saveTo(file); expect(songState(file) == before, firstDifference(before, songState(file)));
        }

        beginTest("export: cancelling the window writes nothing");
        if (auto* d = openDialog(a))
        {
            const auto was = writtenNames();
            EXPORT_GET(*d, cancelBtn).onClick();
            waitFor([] { return findInWindows<ExportDialog>() == nullptr; }, 3000);
            expectEquals(writtenNames(), was);
        }

        testReset(a);

        beginTest("export: same name again gets a number; with numbering off it replaces the file");
        if (auto* d = openDialog(a))
        {
            EXPORT_GET(*d, nameEditor).setText("mix", juce::dontSendNotification); go(d);
            expectEquals(writtenNames(), juce::String("mix (2).wav, mix.wav"));
        }
        two.track->setVolume(-6.0206f);
        if (auto* d = openDialog(a))
        {
            EXPORT_GET(*d, nameEditor).setText("mix", juce::dontSendNotification);
            EXPORT_GET(*d, autoRenameBtn).setToggleState(false, juce::dontSendNotification); go(d);
            expectEquals(writtenNames(), juce::String("mix (2).wav, mix.wav"));
            expectWithinAbsoluteError(levelAt(readWav(out.getChildFile("mix.wav")), 0, 2.5, kSr), 0.1, 1.0e-4, "the volume changed just before");
            expectWithinAbsoluteError(levelAt(readWav(out.getChildFile("mix (2).wav")), 0, 2.5, kSr), 0.2, 1.0e-4, "the other file is untouched");
        }
        two.track->setVolume(0.0f);

        beginTest("export: never replaces the audio the song uses");
        one.track->setName("level_100");
        if (auto* d = openDialog(a))
        {
            const juce::File used = audio("level_100.wav");
            const auto original = used.loadFileAsString();
            press(EXPORT_GET(*d, modeTrackBtn));
            EXPORT_GET(*d, folderEditor).setText(used.getParentDirectory().getFullPathName(), juce::dontSendNotification);
            EXPORT_GET(*d, autoRenameBtn).setToggleState(false, juce::dontSendNotification);
            const auto text = go(d);
            expect(used.loadFileAsString() == original, "the recording is still there");
            expect(audio("level_100 (2).wav").existsAsFile() && audio("Uta.wav").existsAsFile());
            expect(text.contains("2"), "says how many files: " + text);
            audio("level_100 (2).wav").deleteFile(); audio("Uta.wav").deleteFile();
        }
        one.track->setName("Oke");

        beginTest("export: every track muted, or an impossible folder: says so and writes nothing");
        out.deleteRecursively();
        one.track->setMuted(true); two.track->setMuted(true);
        if (auto* d = openDialog(a)) { answering({ { kNothing, "OK" } }, [&] { expect(go(d).isEmpty()); }); expectEquals(writtenNames(), juce::String()); }
        one.track->setMuted(false); two.track->setMuted(false);
        const auto good = out;
        root.getChildFile("a file").replaceWithText("x");
        out = root.getChildFile("a file").getChildFile("inside");
        if (auto* d = openDialog(a)) answering({ { kFailed, "OK" } }, [&] { expect(go(d).isEmpty(), "no success message"); });
        out = good;

        beginTest("export: louder than the limit is turned down only when the setting is on");
        one.track->setVolume(20.0f);   // 0.1 → 1.0、重なる所で 1.2
        for (bool guard : { true, false })
            if (auto* d = openDialog(a))
            {
                a.settings().exportPeakGuard = guard;
                EXPORT_GET(*d, nameEditor).setText(guard ? "guard" : "raw", juce::dontSendNotification); go(d);
                const auto b = readWav(out.getChildFile(guard ? "guard.wav" : "raw.wav"));
                expectWithinAbsoluteError((double) b.getMagnitude(0, b.getNumSamples()), guard ? 0.989 : 1.2, 1.0e-3);
            }
        one.track->setVolume(0.0f);

        beginTest("export: the click is in the 2-mix only while it can be heard");
        a.headers().onAddClickTrack(); pump(40);
        auto* click = a.tracks().getClickTrack();
        expect(click != nullptr); if (click == nullptr) return;
        for (bool muted : { false, true })
            if (auto* d = openDialog(a))
            {
                click->setMuted(muted);
                EXPORT_GET(*d, nameEditor).setText(muted ? "no click" : "click", juce::dontSendNotification); go(d);
                const auto b = readWav(out.getChildFile(muted ? "no click.wav" : "click.wav"));
                expect(muted ? b.getMagnitude(0, 24000) < 0.1001f : b.getMagnitude(0, 24000) > 0.13f, muted ? "muted" : "audible");
            }
        click->setMuted(true);

        beginTest("export: 'do not show again' is remembered");
        if (auto* d = openDialog(a)) expect(go(d, true).isNotEmpty(), "shown this time");
        expect(! AppPreferences::load().showExportCompleteDialog, "saved");
        if (auto* d = openDialog(a)) { const int n = (int) written().size(); expect(go(d).isEmpty(), "not shown"); expectEquals((int) written().size(), n + 1); }

        beginTest("export: the window does not open while recording, the take goes on");
        a.arm(two.track); a.seek(4.0); a.pressRecord(); a.waitForPosition(4.3);
        a.press('e', juce::ModifierKeys::commandModifier); pump(100);
        expect(findInWindows<ExportDialog>() == nullptr && a.recording(), "still recording");
        a.waitForPosition(4.6); a.pressStop(); pump(80);
        expectEquals(clipCount(two.track, 0), 2, "the take is kept");
        if (auto* d = openDialog(a))
        {
            EXPORT_GET(*d, nameEditor).setText("after recording", juce::dontSendNotification); go(d);
            expect(infoOf(out.getChildFile("after recording.wav")).length > (juce::int64) (4.5 * kSr), "the take is inside the exported range");
        }
    }

    // ── 途中でやめる ──
    void testCancel()
    {
        App a; create(a, file);
        std::vector<Voice> v;
        for (int i = 0; i < 3; ++i) v.push_back(addVoice(a, "T" + juce::String(i + 1), 0.1 * (i + 1), { { 0.0, 1.0 } }));
        a.saveTo(file);
        const auto longRange = [&](ExportDialog& d)
        { press(EXPORT_GET(d, rangeBarsBtn)); EXPORT_GET(d, barStartEditor).setText("1"); EXPORT_GET(d, barEndEditor).setText("290"); };   // 580 秒

        beginTest("export: cancel leaves no half-written file; keys and menus do nothing meanwhile");
        for (bool stems : { false, true })
            if (auto* d = openDialog(a))
            {
                out.deleteRecursively();
                longRange(*d);
                if (stems) press(EXPORT_GET(*d, modeTrackBtn));
                bool looked = false;
                answering({ { kProgress, "Cancel", [&]
                {
                    looked = true;
                    const int tracks = a.tracks().getTrackCount();
                    a.press(juce::KeyPress::spaceKey); a.press('r', 0, 'r'); a.pressUndo(); a.press('n', juce::ModifierKeys::commandModifier);
                    a.press('e', juce::ModifierKeys::commandModifier);
                    a.mc.menuItemSelected(1, 0); a.mc.menuItemSelected(6, 0);
                    expect(! a.playing() && ! a.recording() && a.tracks().getTrackCount() == tracks, "ignored while exporting");
                } } }, [&] { expect(go(d).isEmpty(), "no success message"); });
                expect(looked);
                for (auto& f : written())   // やめる前に出来上がっていた分は残ってよいが、中身は欠けていないこと
                    expect(stems && infoOf(f).length == (juce::int64) (580.0 * kSr), "complete or not there: " + f.getFileName());
                expect((int) written().size() < (stems ? 3 : 1), "really stopped");
            }

        beginTest("export: the progress window says what is going on, also while converting to MP3");
        if (auto* d = openDialog(a))
        {
            out.deleteRecursively();
            longRange(*d);
            press(EXPORT_GET(*d, mp3Btn));
            struct Watcher : juce::Timer   // 窓の文を、出ている間ずっと見る
            {
                juce::StringArray seen;
                juce::Image picture;
                void timerCallback() override
                {
                    auto* w = findWindow(jp(kProgress));
                    if (w == nullptr) return;
                    const auto line = w->getDescription().fromLastOccurrenceOf("\n", false, false);
                    if (! seen.contains(line)) { seen.add(line); picture = w->createComponentSnapshot(w->getLocalBounds()); }
                }
            } watcher;
            watcher.startTimer(5);
            go(d);
            watcher.stopTimer();
            expect(watcher.seen.contains(jp(u8"音を作っています")), "creating: " + juce::String(watcher.seen.size()));
            expect(watcher.seen.contains(jp(u8"MP3 に変換しています")), "converting: " + juce::String(watcher.seen.size()));
            expectEquals((int) written().size(), 1);
            if (const auto dir = juce::SystemStats::getEnvironmentVariable("UTAWAVE_EXPORT_SNAPSHOTS", {}); dir.isNotEmpty())
            {
                juce::FileOutputStream png(juce::File(dir).getChildFile("progress.png"));
                juce::PNGImageFormat().writeImageToStream(watcher.picture, png);
            }
        }

        beginTest("export: works again after cancelling, and the song still plays");
        out.deleteRecursively();
        if (auto* d = openDialog(a)) { go(d); expectWithinAbsoluteError(levelAt(readWav(written().empty() ? juce::File() : written()[0]), 0, 0.5, kSr), 0.6, 1.0e-4); }
        a.pressPlay(); expect(a.waitForPosition(0.3), "plays"); a.pressStop();
    }

    // ── でたらめな曲と設定 ──
    void testRandom()
    {
        const auto seeds = juce::StringArray::fromTokens(juce::SystemStats::getEnvironmentVariable("UTAWAVE_EXPORT_SEEDS", "1,24"), ",", {});
        const int first = seeds[0].getIntValue(), count = juce::jmax(1, seeds[1].getIntValue());
        beginTest("export: random songs and settings, every file is what was asked for");
        for (int seed = first; seed < first + count; ++seed) oneRandom(seed);
    }

    void oneRandom(int seed)
    {
        auto r = RandomSong::mixed(seed);
        const auto quarter = [&](int lo, int hi) { return 0.25 * (lo + r.nextInt(hi - lo + 1)); };
        const auto chance  = [&](int percent) { return r.nextInt(100) < percent; };
        out.deleteRecursively();
        file = projectPath("Random" + juce::String(seed));
        App a; create(a, file);
        a.prefs().showExportCompleteDialog = chance(50);

        // 曲
        const char* names[] = { "Uta", "Uta", "A/B:C", "", u8"ハモリ 上", "Oke." };
        std::vector<Voice> voices;
        Track* folder = nullptr;
        const int n = 1 + r.nextInt(6);
        for (int i = 0; i < n; ++i)
        {
            std::vector<Clip> clips;
            double at = quarter(0, 4);
            for (int c = 1 + r.nextInt(3); --c >= 0;) { clips.push_back({ at, quarter(1, 6) }); at = clips.back().start + clips.back().length + quarter(0, 3); }
            auto v = addVoice(a, jp(names[r.nextInt(6)]), 0.01 * (1 << i), clips);
            const float volumes[] = { 0.0f, 0.0f, -6.0f, 3.0f, -20.0f };
            v.track->setVolume(volumes[r.nextInt(5)]);
            v.track->setPan(chance(50) ? 0.0f : r.nextFloat() * 2.0f - 1.0f);
            v.track->setMuted(chance(25)); v.track->setSoloed(chance(15));
            voices.push_back(v);
        }
        if (chance(50))
        {
            folder = a.tracks().addFolderTrack();
            folder->setVolume(-3.0f); folder->setPan(chance(50) ? 0.0f : 0.5f); folder->setMuted(chance(25));
            for (auto& v : voices) if (chance(50)) v.track->setFolderParent(folder);
            a.tracks().normalizeFolderContiguity();
        }
        std::sort(voices.begin(), voices.end(), [&](auto& x, auto& y) { return a.tracks().indexOf(x.track) < a.tracks().indexOf(y.track); });
        a.engine().invalidatePlayback();

        double songEnd = 0.0;
        const auto audible = [&](const Voice& v) { return ! v.track->isMuted() && ! (v.track->getFolderParent() != nullptr && folder->isMuted()); };
        for (auto& v : voices) for (auto& c : v.clips) songEnd = juce::jmax(songEnd, c.start + c.length);

        // 範囲
        double from = 0.0, to = songEnd;
        const int range = r.nextInt(3);
        if (range == 1)
        {
            from = quarter(0, 8); to = from + quarter(1, 12);
            a.loop().start = from; a.loop().end = to;
        }
        auto* d = openDialog(a);
        expect(d != nullptr); if (d == nullptr) return;
        if (range == 1) press(EXPORT_GET(*d, rangeRulerBtn));
        if (range == 2)
        {
            const int bar1 = 1 + r.nextInt(3), bar2 = bar1 + r.nextInt(3);   // 120 BPM・4/4 = 1 小節 2 秒
            press(EXPORT_GET(*d, rangeBarsBtn));
            EXPORT_GET(*d, barStartEditor).setText(juce::String(bar1)); EXPORT_GET(*d, barEndEditor).setText(juce::String(bar2));
            from = (bar1 - 1) * 2.0; to = bar2 * 2.0;
        }
        // 形式
        const int  format = 1 + r.nextInt(3);   // WAV / AIFF / MP3
        const int  rates[] = { 1, 44100, 48000 }, depths[] = { 16, 24, 32 };
        const int  rateId = rates[r.nextInt(3)];
        int        bits = depths[r.nextInt(3)];
        const double rate = rateId == 1 ? kSr : (double) rateId;
        EXPORT_GET(*d, bitDepthBox).setSelectedId(bits, juce::sendNotificationSync);
        if (format == 2) press(EXPORT_GET(*d, aiffBtn));
        if (format == 3) press(EXPORT_GET(*d, mp3Btn));
        EXPORT_GET(*d, sampleRateBox).setSelectedId(rateId, juce::sendNotificationSync);
        if (format == 2) bits = juce::jmin(24, bits);

        // 期待するファイル: 名前と、時刻ごとの左右の高さ
        struct Want { juce::String name; int channels; std::function<std::pair<double, double>(double)> level; };
        std::vector<Want> want;
        const juce::String ext = format == 1 ? ".wav" : format == 2 ? ".aiff" : ".mp3";
        const auto post = [&](const Voice& v, double t) -> std::pair<double, double>
        {
            double l = v.at(t) * gainOf(v.track) * leftOf(v.track), rr = v.at(t) * gainOf(v.track) * rightOf(v.track);
            if (auto* f = v.track->getFolderParent()) { l *= gainOf(f) * leftOf(f); rr *= gainOf(f) * rightOf(f); }
            return { l, rr };
        };
        juce::String about = "seed " + juce::String(seed) + ": ";
        const bool stems = chance(50);
        if (stems)
        {
            press(EXPORT_GET(*d, modeTrackBtn));
            juce::StringArray used;
            for (int i = 0; i < (int) voices.size(); ++i)
            {
                const auto v = voices[(size_t) i];
                const bool on = chance(75), mono = chance(50), pre = chance(50);
                auto& row = EXPORT_GET(*d, trackList).getRow(i);
                row.tick.setToggleState(on, juce::dontSendNotification);
                press(mono ? row.mono : row.stereo);
                press(pre ? row.pre : row.post);
                if (! on) continue;
                auto base = juce::File::createLegalFileName(v.track->getName());
                if (base.isEmpty()) base = "Track" + juce::String(a.tracks().indexOf(v.track) + 1);
                auto name = base;
                for (int k = 2; used.contains(name, true); ++k) name = base + " (" + juce::String(k) + ")";
                used.add(name);
                want.push_back({ name + ext, mono ? 1 : 2, [v, pre, post](double t) { return pre ? std::pair<double, double>(v.at(t), v.at(t)) : post(v, t); } });
                about << name << (pre ? " pre" : " post") << (mono ? " mono, " : " stereo, ");
            }
        }
        else
        {
            const bool mono = chance(50);
            press(mono ? EXPORT_GET(*d, mixMonoBtn) : EXPORT_GET(*d, mixStereoBtn));
            EXPORT_GET(*d, nameEditor).setText("Mix", juce::dontSendNotification);
            want.push_back({ "Mix" + ext, mono ? 1 : 2, [&](double t)
            {
                std::pair<double, double> s { 0.0, 0.0 };
                for (auto& v : voices) if (audible(v)) { const auto x = post(v, t); s.first += x.first; s.second += x.second; }
                return s;
            } });
            about << "mix" << (mono ? " mono" : " stereo");
            if (std::none_of(voices.begin(), voices.end(), audible)) want.clear();
        }

        // 書き出す
        const juce::String before = (a.saveTo(file), songState(file));
        if (want.empty())
        {
            answering({ { stems ? u8"トラック未選択" : kNothing, "OK" } }, [&] { EXPORT_GET(*d, exportBtn).onClick(); });
            if (findInWindows<ExportDialog>() != nullptr) { EXPORT_GET(*d, cancelBtn).onClick(); pump(60); }
            expectEquals(writtenNames(), juce::String(), about);
            return;
        }
        expect(go(d).isNotEmpty() == a.prefs().showExportCompleteDialog, about + " message");

        juce::StringArray names2; for (auto& w : want) names2.add(w.name);
        names2.sort(false);
        auto got = juce::StringArray::fromTokens(writtenNames(), ",", {}); got.trim(); got.sort(false);
        expectEquals(got.joinIntoString(", "), names2.joinIntoString(", "), about);
        for (auto& w : want)
        {
            const auto f = out.getChildFile(w.name);
            const auto i = infoOf(f);
            expectEquals(i.channels, w.channels, about + w.name); expectEquals(i.rate, rate, about + w.name);
            const auto b = readWav(f);
            if (format == 3) { expect(std::abs((double) i.length / rate - (to - from)) < 0.1, about + w.name + " length"); continue; }
            expectEquals(i.length, (juce::int64) std::round((to - from) * rate), about + w.name + " length");
            expect(i.bits == bits && i.isFloat == (bits == 32), about + w.name + " depth");
            int wrong = 0; juce::String where;
            for (double t = from + 0.125; t < to; t += 0.25)
            {
                auto [l, rr] = w.level(t);
                if (w.channels == 1) l = rr = 0.5 * (l + rr);
                for (int ch = 0; ch < w.channels; ++ch)
                    if (const auto is = levelAt(b, ch, t - from, rate), should = ch == 0 ? l : rr; std::abs(is - should) > 3.0e-4 && ++wrong == 1)
                        where = " at " + juce::String(t, 3) + " s, ch " + juce::String(ch) + ": " + juce::String(is, 5) + " instead of " + juce::String(should, 5);
            }
            expect(wrong == 0, about + w.name + where + " (" + juce::String(wrong) + " places)");
        }
        expect(! a.dirty(), about + " exporting is not a change");
        a.saveTo(file); expect(songState(file) == before, about + firstDifference(before, songState(file)));
    }
};
static ExportFlow exportCases  ("exporting a song",        &ExportFlow::testCases);
static ExportFlow exportCancel ("cancelling an export",    &ExportFlow::testCancel);
static ExportFlow exportRandom ("random exports",          &ExportFlow::testRandom);
