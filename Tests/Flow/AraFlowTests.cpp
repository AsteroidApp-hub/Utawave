// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// ARA プラグイン (Melodyne) を、本物の画面から使うテスト (手元だけ。CI では何もしない)。
//   UTAWAVE_ARA_PLUGIN=/Library/Audio/Plug-Ins/VST3/Melodyne.vst3  UTAWAVE_ARA_SEEDS=開始,個数  UTAWAVE_ARA_STEPS=手数
//
// 声の代わりに 1 秒ごとに高さの変わる音を置き、書き出した音の高さで「どのクリップの、どの部分が、いつ鳴ったか」を見る。
// 1 手ごとに、鳴るべき時に鳴るべき高さの音が出ているか・プラグインが受け持つクリップの数が合っているかを確かめる。
// ホームフォルダは差し替えてあるので、プラグインの普段の設定は変わらない

#include "FlowCommon.h"
#include "../../Source/ARA/AraHost.h"
#include "../../Source/VST/PluginManager.h"

namespace peek
{
    FLOW_EXPOSE(pluginManager, PluginManager MainComponent::*)
    FLOW_EXPOSE(araHost,       AraHost MainComponent::*)
    FLOW_EXPOSE(exportInProgress, bool MainComponent::*)
}

class AraFlowTests : public FlowTest
{
public:
    explicit AraFlowTests(bool isRandom) : FlowTest(isRandom ? "ARA: random edits" : "ARA: on screen"), random(isRandom) {}

    void runTest() override
    {
        beginTest("ARA");
        const auto path = juce::SystemStats::getEnvironmentVariable("UTAWAVE_ARA_PLUGIN", {});
        if (path.isEmpty()) { expect(true); return; }
        juce::VST3PluginFormat vst3;
        found.clear();
        vst3.findAllTypesForFile(found, path);
        expect(! found.isEmpty(), "the plug-in is found");
        if (found.isEmpty()) return;
        if (random) testRandom(); else testOnScreen();
        app = nullptr;
        found.clear();
    }

private:
    const bool random;
    juce::OwnedArray<juce::PluginDescription> found;
    App* app {};
    bool broken { false };   // 確かめた結果が合わなかった (でたらめな操作はそこで止める)
    juce::File file;

    static constexpr double kSongEnd = 16.0;
    AraHost& host() { return FLOW_GET(app->mc, araHost); }
    Track* track(int i) { return app->tracks().getTrack(i); }
    AudioClip* clip(int t, int n = 0) { const auto c = sortedClips(track(t), 0); return n < (int) c.size() ? c[(size_t) n] : nullptr; }

    // ── 音 ──
    // name の数字が、最初の音の高さ。1 秒ごとに半音 2 つずつ上がる
    static double noteOf(const juce::File& f, double sec)
    {
        const int base = f.getFileName().retainCharacters("0123456789").substring(0, 2).getIntValue();
        return base > 0 ? base + 2 * (int) std::floor(sec) : 0.0;
    }
    static void writeVoice(const juce::File& f, int secs)
    {
        f.getParentDirectory().createDirectory();
        const int sr = (int) kSr, n = sr * secs;
        juce::AudioBuffer<float> b(1, n);
        double ph = 0.0;
        for (int i = 0; i < n; ++i)
        {
            ph += juce::MathConstants<double>::twoPi * 440.0 * std::pow(2.0, (noteOf(f, i / kSr) - 69.0) / 12.0) / kSr;
            double v = 0.0;
            for (int h = 1; h <= 6; ++h) v += std::sin(ph * h) / h;
            const int in = i % sr;
            b.setSample(0, i, (float) (0.25 * v * juce::jmin(1.0, juce::jmin(in, sr - in) / 960.0)));
        }
        std::unique_ptr<juce::OutputStream> os = std::make_unique<juce::FileOutputStream>(f);
        juce::WavAudioFormat w;
        w.createWriterFor(os, juce::AudioFormatWriterOptions{}.withSampleRate(kSr).withNumChannels(1).withBitsPerSample(24))->writeFromAudioSampleBuffer(b, 0, n);
    }
    // at 秒あたりの音の高さ (MIDI 番号)。鳴っていなければ 0
    static double heard(const juce::AudioBuffer<float>& b, double at)
    {
        const int n = 2400, from = (int) (at * kSr) - n / 2;
        if (from < 0 || from + 2 * n >= b.getNumSamples()) return 0.0;
        const auto* d = b.getReadPointer(0) + from;
        double e = 0.0;
        for (int i = 0; i < n; ++i) e += d[i] * d[i];
        if (e < 0.5) return 0.0;
        double best = 0.0; int lag = 0;
        for (int l = 60; l < 700; ++l)
        {
            double c = 0.0, q = 1.0e-9;
            for (int i = 0; i < n; i += 5) { c += d[i] * d[i + l]; q += d[i + l] * d[i + l]; }
            const double r = c / std::sqrt(q * e * 0.2);
            if (r > best + 0.01) { best = r; lag = l; }
        }
        return lag > 0 ? 69.0 + 12.0 * std::log2(kSr / lag / 440.0) : 0.0;
    }

    // ── 確かめる ──
    void ready()
    {
        pump(150);   // 1 秒に 20 回の処理が、クリップの変化をプラグインへ伝える
        expect(waitFor([&] { return ! host().isAnalysisPending(); }, 30000), "the analysis ends");
        pump(80);
    }
    int araClips(bool playedOnly)
    {
        int n = 0;
        for (int t = 0; t < app->tracks().getTrackCount(); ++t)
            for (auto* c : sortedClips(track(t), 0)) n += c->getAra().isActive() && (! playedOnly || c->getAra().isRendered()) ? 1 : 0;
        return n;
    }
    static int sum(const juce::String& status, const juce::String& key)
    {
        int n = 0;
        for (auto& l : juce::StringArray::fromLines(status)) if (l.contains(key)) n += l.fromFirstOccurrenceOf(key, false, false).getIntValue();
        return n;
    }
    void check(const juce::String& what)
    {
        ready();
        const auto status = host().getDebugStatus();
        broken = broken || sum(status, " playing=") != araClips(true);
        expectEquals(sum(status, " playing="), araClips(true), what + ": clips played by the plug-in\n" + status);
        for (int t = 0; t < app->tracks().getTrackCount(); ++t)
        {
            juce::AudioBuffer<float> b;
            app->engine().preparePlayback(app->tracks());
            // アプリの書き出しと同じく、別のスレッドで行い、画面のスレッドは動かしておく
            const juce::ScopedValueSetter<bool> exporting(FLOW_GET(app->mc, exportInProgress), true);
            std::atomic<bool> done { false };
            std::thread worker([&] { app->engine().renderOfflineRange(0.0, kSongEnd, b, {}, { t }); done = true; });
            const bool ended = waitFor([&] { return done.load(); }, 60000);
            expect(ended, what + ": the export stopped halfway");
            if (! ended) { std::cout << "STUCK " << what << "\n" << clipList() << status << std::endl; std::_Exit(4); }
            worker.join();
            juce::String wrong;
            const auto clips = sortedClips(track(t), 0);
            for (double at = 0.1; at < kSongEnd - 0.2; at += 0.17)
            {
                AudioClip* here = nullptr; int n = 0; bool nearEdge = false;
                for (auto* c : clips)
                {
                    const double s = c->getStartPosition(), e = c->getEndPosition();
                    if (at > s && at < e) { here = c; ++n; }
                    nearEdge = nearEdge || std::abs(at - s) < 0.12 + c->getFadeInSecs() || std::abs(at - e) < 0.12 + c->getFadeOutSecs();
                }
                if (nearEdge || n > 1) continue;
                const double src = here != nullptr ? here->getFileOffset() + at - here->getStartPosition() : 0.0;
                if (here != nullptr && (std::abs(src - std::round(src)) < 0.12 || src > 3.85)) continue;
                const double want = here != nullptr ? noteOf(here->getFile(), src) : 0.0, got = heard(b, at);
                if (std::abs(want - got) > 0.6) wrong << " " << juce::String(at, 1) << "s " << juce::String(want, 1) << ">" << juce::String(got, 1);
            }
            broken = broken || wrong.isNotEmpty();
            expect(wrong.isEmpty(), what + ": track " + juce::String(t) + " sounds wrong at" + wrong.substring(0, 300) + "\n" + (wrong.isEmpty() ? juce::String() : clipList() + status));
        }
        expectNoDialog(what);
    }
    juce::String clipList()
    {
        const auto num = [](double v) { return juce::String(v + 1.0e-9, 3); };   // 丸めの境目ちょうどの値が、保存の端数で別の表示にならないように
        juce::String s;
        for (int t = 0; t < app->tracks().getTrackCount(); ++t)
            for (auto* c : sortedClips(track(t), 0))
                s << "  t" << t << " " << c->getFile().getFileName() << " " << num(c->getStartPosition()) << "-" << num(c->getEndPosition()) << " offset " << num(c->getFileOffset())
                  << (c->getAra().isActive() ? (c->getAra().isRendered() ? " ARA" : " bypassed") : "") << "\n";
        return s;
    }

    // ── 操作 ──
    juce::Point<int> on(AudioClip* c, int t, double at = 0.5)
    {
        auto& tv = app->timeline();
        const double pps = tv.getHorizontalZoom() * app->settings().initialBpm / 60.0;
        return { (int) ((c->getStartPosition() + c->getDuration() * at) * pps - tv.getScrollX()),
                 tv.getRuler().getDesiredHeight() + app->tracks().getTrackY(t) - tv.getScrollY() + track(t)->getLaneTop(0) + track(t)->getLaneRowHeight(0) * 3 / 4 };
    }
    bool ara(int t, int n, const juce::String& item) { rightClickAt(app->timeline(), on(clip(t, n), t)); const bool ok = Menu::choose({ "ARA", item }); pump(40); return ok; }
    void select(int t, int n) { app->timeline().clearSelectionsAfterExternalEdit(); clickAt(app->timeline(), on(clip(t, n), t)); }
    static juce::AudioProcessorEditor* editor() { return findInWindows<juce::AudioProcessorEditor>(); }
    static void closeEditor()
    {
        if (auto* e = editor()) if (auto* w = e->findParentComponentOfClass<juce::DocumentWindow>()) w->closeButtonPressed();
        pump(80);
    }
    void openEditor(int t, int n) { app->timeline().onOpenAraEditor(track(t), clip(t, n)); pump(250); }

    void addPlugin(App& a) { for (auto* d : found) FLOW_GET(a.mc, pluginManager).getKnownPluginListRW().addType(*d); }
    juce::File audio(const juce::String& n) { return file.getParentDirectory().getChildFile("Audio").getChildFile(n); }
    void build(App& a, const juce::String& name)
    {
        app = &a;
        a.mc.setSize(1500, 900);
        addPlugin(a);
        file = projectPath(name);
        create(a, file);
        writeVoice(audio("voice50.wav"), 4);
        writeVoice(audio("voice62.wav"), 4);
        a.addTrack()->addClipToLane0(audio("voice50.wav"), 1.0, 4.0);
        track(0)->addClipToLane0(audio("voice62.wav"), 7.0, 4.0);
        a.addTrack()->addClipToLane0(audio("voice62.wav"), 2.0, 4.0);
        a.headers().onTrackChanged();
        a.timeline().setHorizontalZoom(40.0);   // 16 秒までが画面に入る
        a.undo().clearUndoHistory();
        pump(60);
    }
    void reopen(const char* what)
    {
        const auto before = clipList();
        expect(app->mc.openExistingProject(file), juce::String(what) + ": opens");
        expectEquals(clipList(), before, juce::String(what) + ": the same clips");
    }

    void testOnScreen()
    {
        const juce::String melodyne = found[0]->name, bypass = jp(u8"バイパス"), remove = jp(u8"解除"), render = jp(u8"レンダー"), openIt = jp(u8"ARA エディタを開く");

        beginTest("ARA: apply from the menu, bypass, take off");
        {
            App a; build(a, "AraMenu"); check("before");
            expect(ara(0, 0, melodyne)); expect(ara(0, 1, melodyne)); expect(ara(1, 0, melodyne));
            expectEquals(araClips(true), 3); check("applied");
            expect(ara(0, 1, bypass)); expectEquals(araClips(true), 2); check("bypassed");
            expect(ara(0, 1, bypass)); expectEquals(araClips(true), 3); check("on again");
            expect(ara(1, 0, bypass)); check("the only clip of a track is bypassed");   // 書き出しが終わらなくなる問題があった
            expect(ara(1, 0, bypass)); check("and back");
            expect(ara(1, 0, remove)); expectEquals(araClips(false), 2); check("taken off");
            expect(ara(1, 0, melodyne)); check("applied again");

            beginTest("ARA: the window opens, closes and follows its clip");
            expect(editor() != nullptr, "opens by itself when applied"); while (editor() != nullptr) closeEditor();
            expect(ara(0, 0, openIt)); pump(300); expect(editor() != nullptr, "opens from the menu");
            check("window open");
            openEditor(0, 1); expect(editor() != nullptr); int windows = 0;
            for (int i = 0; i < juce::TopLevelWindow::getNumTopLevelWindows(); ++i) windows += juce::TopLevelWindow::getTopLevelWindow(i)->isVisible() && findPart<juce::AudioProcessorEditor>(*juce::TopLevelWindow::getTopLevelWindow(i)) != nullptr ? 1 : 0;
            expectEquals(windows, 1, "one window per track");
            openEditor(1, 0); check("two windows");
            closeEditor(); closeEditor(); expect(editor() == nullptr, "closed");
            openEditor(0, 0); a.seek(0.5); a.pressPlay(); pump(500); closeEditor(); pump(100); openEditor(0, 0); pump(200); a.pressStop(); check("opened and closed while playing");

            beginTest("ARA: things that go away while the window is open");
            openEditor(1, 0);
            a.headers().onTracksDeleteRequest({ 1 }); pump(120); expect(a.tracks().getTrackCount() == 1); check("track deleted");
            a.pressUndo(); check("track is back");
            closeEditor(); closeEditor(); openEditor(0, 1);
            select(0, 1); a.press(juce::KeyPress::deleteKey); pump(120); expect(clip(0, 1) == nullptr); check("clip deleted");
            a.pressUndo(); check("clip is back");
            expect(ara(0, 0, remove)); expect(ara(0, 1, remove)); pump(150); check("all taken off with the window open");
            expect(ara(0, 0, melodyne)); expect(ara(0, 1, melodyne)); check("and applied again");
        }

        beginTest("ARA: render makes an ordinary clip with the same sound");
        {
            App a; build(a, "AraRender");
            expect(ara(0, 0, melodyne)); check("applied");
            const auto old = clip(0)->getFile();
            expect(ara(0, 0, render)); expect(waitFor([&] { return clip(0)->getFile() != old; }), "a new file");
            expect(! clip(0)->getAra().isActive() && clip(0)->getFile().existsAsFile());
            const auto rendered = readWav(clip(0)->getFile());
            for (double at : { 0.5, 1.5, 2.5, 3.5 })
                expectWithinAbsoluteError(heard(rendered, at + clip(0)->getFileOffset()), noteOf(old, at), 0.6, "in the rendered file");
            a.pressUndo(); expect(clip(0)->getFile() == old && clip(0)->getAra().isActive()); check("render undone");
        }

        beginTest("ARA: save, open, other folder, auto save, moved folder");
        {
            App a; build(a, "AraSave");
            expect(ara(0, 0, melodyne)); expect(ara(1, 0, melodyne)); ready();
            openEditor(0, 0); expect(a.saveTo(file)); check("saved with the window open");
            const auto stored = [&] { return file.getParentDirectory().getChildFile("ARA").findChildFiles(juce::File::findFiles, true, "*.araarchive").size(); };
            expectEquals(stored(), 1);
            const auto restores = [&] { return sum(host().getDebugStatus(), "archiveRestores="); };
            const auto stale = [&] { return sum(host().getDebugStatus(), "staleSkipped="); };
            int r = restores(); const int s = stale();
            reopen("open"); expect(editor() == nullptr, "the window belongs to the old song"); check("opened");
            expectEquals(restores(), r + 1, "the edits come back"); expectEquals(stale(), s);

            const auto old = file; file = projectPath("AraSaveOther"); r = restores();
            expect(a.saveTo(file)); check("saved elsewhere"); expectEquals(stored(), 1);
            expect(clip(0)->getFile().isAChildOf(file.getParentDirectory()), "the sound went along");
            reopen("open the copy"); check("opened the copy"); expectEquals(stale(), s, "nothing was thrown away");
            expect(a.mc.openExistingProject(old)); check("the first one still works");

            expect(ara(0, 1, melodyne)); expect(a.dirty()); file = old; a.autoSave(); expect(! a.dirty()); reopen("after an auto save"); check("after an auto save");
            expectEquals(araClips(true), 3);

            create(a, projectPath("Other")); check("another song");
            const auto moved = root.getChildFile("Moved place"); expect(old.getParentDirectory().moveFileTo(moved)); file = moved.getChildFile(old.getFileName());
            expect(a.mc.openExistingProject(file)); expectEquals(araClips(true), 3); check("the whole folder was moved"); expectEquals(stale(), s);
        }
        beginTest("ARA: the app closes with the window open while playing");
        { App a; build(a, "AraClose"); expect(ara(0, 0, melodyne)); ready(); openEditor(0, 0); a.pressPlay(); pump(200); }
        expect(editor() == nullptr);
        expectNoDialog("closed");
    }

    void testRandom()
    {
        int first = 1, count = 2;
        const auto env = juce::StringArray::fromTokens(juce::SystemStats::getEnvironmentVariable("UTAWAVE_ARA_SEEDS", {}), ",", {});
        if (env.size() == 2) { first = env[0].getIntValue(); count = env[1].getIntValue(); }
        const int steps = juce::SystemStats::getEnvironmentVariable("UTAWAVE_ARA_STEPS", "25").getIntValue();
        const juce::String melodyne = found[0]->name;
        for (int seed = first; seed < first + count; ++seed)
        {
            beginTest("ARA: random edits, seed " + juce::String(seed));
            juce::Random r(seed * 7919);
            App a; build(a, "AraRandom" + juce::String(seed));
            expect(ara(0, 0, melodyne)); expect(ara(1, 0, melodyne));
            broken = false;
            juce::String log;
            for (int i = 0; i < steps && ! broken; ++i)
            {
                const int t = r.nextInt(a.tracks().getTrackCount());
                const int n = (int) sortedClips(track(t), 0).size();
                const int c = n > 0 ? r.nextInt(n) : 0;
                const int what = r.nextInt(18);
                juce::String did = "nothing";
                const auto drag = [&](double from, double secs)
                {
                    const double pps = a.timeline().getHorizontalZoom() * a.settings().initialBpm / 60.0;
                    const auto p = on(clip(t, c), t, from);
                    dragFromTo(a.timeline(), p, p + juce::Point<int>((int) (secs * pps), 0));
                };
                if (n > 0) switch (what)
                {
                    case 0: case 1: did = "move";   drag(0.5, r.nextInt(5) - 2.0); break;
                    case 2: did = "split";          clickAt(a.timeline(), on(clip(t, c), t, 0.2 + 0.6 * r.nextDouble()), juce::ModifierKeys::altModifier); break;
                    case 3: did = "trim the start"; drag(0.002, r.nextInt(3) * 0.5 - 0.5); break;
                    case 4: did = "trim the end";   drag(0.998, r.nextInt(3) * 0.5 - 0.5); break;
                    case 5: did = "duplicate";      select(t, c); a.press('d', juce::ModifierKeys::commandModifier); break;
                    case 6: did = "copy and paste"; select(t, c); a.press('c', juce::ModifierKeys::commandModifier); a.seek(r.nextInt(12)); a.press('v', juce::ModifierKeys::commandModifier); break;
                    case 7: did = "delete";         if (n > 1) { select(t, c); a.press(juce::KeyPress::deleteKey); } break;
                    case 8: did = "apply or take off"; ara(t, c, clip(t, c)->getAra().isActive() ? jp(u8"解除") : melodyne); break;
                    case 9: did = "bypass";         if (clip(t, c)->getAra().isActive()) ara(t, c, jp(u8"バイパス")); break;
                    case 10: did = "window";        if (editor() != nullptr) closeEditor(); else if (clip(t, c)->getAra().isActive()) openEditor(t, c); break;
                    case 11: did = "duplicate the track"; if (a.tracks().getTrackCount() < 4) a.headers().onTrackDuplicateRequest(t, false); break;
                    case 12: did = "delete the track"; if (a.tracks().getTrackCount() > 2) a.headers().onTracksDeleteRequest({ t }); break;
                    case 13: did = "save and open"; expect(a.saveTo(file)); reopen("random"); break;
                    case 14: did = "play";          a.seek(r.nextInt(8)); a.pressPlay(); pump(200); a.pressStop(); break;
                    default: break;
                }
                if (what >= 15) { did = what == 17 ? "redo" : "undo"; for (int k = r.nextInt(3); k >= 0; --k) if (what == 17) a.pressRedo(); else a.pressUndo(); }
                std::cout << "step " << i << " " << did << std::endl;
                log << did << " t" << t << "c" << c << ", ";
                check("seed " + juce::String(seed) + " step " + juce::String(i) + " after: " + log.substring(juce::jmax(0, log.length() - 300)));
            }
            closeEditor(); closeEditor(); closeEditor(); closeEditor();
        }
    }
};
static AraFlowTests araScreen(false), araRandom(true);
