// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// あまり使わない小さな窓のテスト (歌詞パッド / タップテンポ / プラグイン管理 / MIDI の取り込み)。
// 本物の画面で開き、ボタンを押して、曲と設定がそのとおりに変わるかを確かめる。

#include "FlowCommon.h"
#include "ScannerWatch.h"
#include "../../Source/UI/LyricsView.h"
#include "../../Source/UI/Notice.h"
#include "../../Source/UI/ProgressJob.h"
#include "../../Source/UI/TapTempoDialog.h"
#include "../../Source/UI/PluginManagerDialog.h"
#include "../../Source/MIDI/MidiImportDialog.h"
#include "../../Source/Audio/builtin/BuiltInFactory.h"

#if JUCE_MAC   // TestWindows.mm
bool isFloatingNativeWindow(void* view);
int  orderOfNativeWindow(void* view);
juce::String foreignWindowsBetween(void* upper, void* lower);
void sendNativeWindowToBack(void* view);
void pretendAppIsActive(bool);
#elif JUCE_WINDOWS   // TestWindows_win.cpp
bool isOwnedNativeWindow(void* window, void* owner);
bool isFloatingNativeWindow(void* window);
bool isOnTaskbar(void* window);
#endif

namespace peek
{
    FLOW_EXPOSE(statusBar,          StatusBar MainComponent::*)
    FLOW_EXPOSE(masterPanel,        MasterPanel MainComponent::*)
    FLOW_EXPOSE(pluginManager,      PluginManager MainComponent::*)
    FLOW_EXPOSE(pluginWindows,      PluginWindows MainComponent::*)
    FLOW_EXPOSE(lyricsPad,          LyricsPad MainComponent::*)
    FLOW_EXPOSE(menuItemSelected,   void (MainComponent::*)(int, int))
}

class SmallWindowTests : public FlowTest
{
public:
    SmallWindowTests(const char* name, void (SmallWindowTests::*what)()) : FlowTest(name), run(what) {}
    void runTest() override { (this->*run)(); }

    static std::vector<std::unique_ptr<SmallWindowTests>> all()
    {
        std::vector<std::unique_ptr<SmallWindowTests>> v;
        const auto add = [&](const char* name, void (SmallWindowTests::*what)()) { v.push_back(std::make_unique<SmallWindowTests>(name, what)); };
        add("notices", &SmallWindowTests::testNotices);
        add("status bar", &SmallWindowTests::testStatusBar);
        add("master level numbers", &SmallWindowTests::testMasterNumbers);
        add("windows in front", &SmallWindowTests::testWindowOrder);
        add("lyrics pad", &SmallWindowTests::testLyrics);
        add("tap tempo", &SmallWindowTests::testTapTempo);
        add("plugin manager", &SmallWindowTests::testPluginManager);
        add("midi import window", &SmallWindowTests::testMidiImport);
        return v;
    }

private:
    void (SmallWindowTests::*run)();

    static void press(juce::Component& in, const char* text)
    {
        if (auto* b = findButton(in, text)) b->triggerClick();
        settle();
    }
    // 上の表示がこのテンポになっているか
    static bool shows(App& a, double bpm)
    {
        for (auto* l : allParts<juce::Label>(a.toolbar())) if (std::abs(l->getText().getDoubleValue() - bpm) < 0.051) return true;
        return false;
    }
    // ── 下の帯 ──
    void testStatusBar()
    {
        StatusBar bar;
        int rate = 0, help = 0, lyrics = 0;
        bar.onSampleRateClicked = [&] { ++rate; };
        bar.onHelpClicked       = [&] { ++help; };
        bar.onLyricsClicked     = [&] { ++lyrics; };
        bar.getCpuPercent       = [] { return 12.3; };
        bar.setSize(1000, 22);
        bar.setBitDepth(24);
        const auto picture = [&](const char* name)
        {
            const auto img = bar.createComponentSnapshot(bar.getLocalBounds(), false, 2.0f);
            if (const auto dir = juce::SystemStats::getEnvironmentVariable("UTAWAVE_BAR_IMAGE", {}); dir.isNotEmpty())
                if (juce::FileOutputStream out(juce::File(dir).getChildFile(juce::String(name) + ".png")); out.openedOk())
                { out.setPosition(0); out.truncate(); juce::PNGImageFormat().writeImageToStream(img, out); }
            return img;
        };
        const auto same = [](const juce::Image& a, const juce::Image& b)
        {
            for (int y = 0; y < a.getHeight(); ++y) for (int x = 0; x < a.getWidth(); ++x) if (a.getPixelAt(x, y) != b.getPixelAt(x, y)) return false;
            return true;
        };
        // x の所をマウスで触り、押す
        const auto over  = [&](int x) { bar.mouseMove(mouseAt(bar, { x, 11 }, 0, { x, 11 })); return bar.getMouseCursor() == juce::MouseCursor::PointingHandCursor; };
        const auto click = [&](int x) { bar.mouseDown(mouseAt(bar, { x, 11 }, juce::ModifierKeys::leftButtonModifier, { x, 11 })); return std::array<int, 3> { rate, lyrics, help }; };
        using Clicks = std::array<int, 3>;

        beginTest("status bar: the right end opens the lyrics and the shortcuts");
        bar.setSampleRates(48000.0, {});
        const auto plain = picture("plain");
        expect(over(930));   expect(! same(plain, picture("shortcuts")), "lit under the mouse");
        expect(over(800));   expect(! over(500)); expect(same(plain, picture("away")), "back to normal");
        expect(click(930) == Clicks { 0, 0, 1 }); expect(click(800) == Clicks { 0, 1, 1 }); expect(click(500) == Clicks { 0, 1, 1 });

        beginTest("status bar: the sample rate can be pressed only while the files differ from the device");
        expect(! over(300)); expect(click(300) == Clicks { 0, 1, 1 });
        bar.setSampleRates(48000.0, { 44100.0 });
        expect(! same(plain, picture("different")), "shown in red");
        expect(over(300));   expect(click(300) == Clicks { 1, 1, 1 });
        bar.setSampleRates(48000.0, {});
        expect(bar.getMouseCursor() == juce::MouseCursor::NormalCursor, "no longer a button");
        expect(same(plain, picture("matched again")), "and not lit any more");

        beginTest("status bar: messages, and loading waveforms first");
        bar.setMessage("saved", 60000);  const auto saved = picture("message"); expect(! same(plain, saved));
        bar.setWaveformProgress(3, 10);  expect(! same(saved, picture("loading")));
        bar.setWaveformProgress(0, 10);  expect(same(saved, picture("loaded")), "the message comes back");

        beginTest("status bar: a very narrow window");
        bar.setSize(200, 22); picture("narrow");
        expect(click(190) == Clicks { 1, 1, 2 }, "the right end still works");
    }

    void menu(App& a, int id) { FLOW_GET(a.mc, menuItemSelected)(id, 0); settle(); }

    // ── 案内と確認の画面 ──
    void testNotices()
    {
        App a;
        create(a, projectPath("Notices"));
        juce::StringArray chosen;
        const auto question = [&chosen](int escape)
        {
            Notice::choose(Notice::Icon::QuestionIcon, "Q", "text",
                           { { "Yes", [&chosen] { chosen.add("yes"); Notice::info("From yes", "text"); } }, { "No", [&chosen] { chosen.add("no"); } } }, escape);
        };
        const auto escape = [] { if (auto* p = currentDialog()->getPeer()) p->handleKeyPress(juce::KeyPress(juce::KeyPress::escapeKey)); };
        const auto taken  = [&chosen] { const auto s = chosen.joinIntoString(","); chosen.clear(); return s; };

        beginTest("notices: shown one after another, in the order they came, without waiting");
        answering({ { "First", "OK" }, { "Q", "Yes" }, { "Last", "OK" }, { "From yes", "OK" } }, [&]
        {
            Notice::warn("First", "text");
            question(1);
            Notice::info("Last", "text");
            expect(chosen.isEmpty(), "returns before anything is answered");
        });
        expectEquals(taken(), juce::String("yes"));

        beginTest("notices: the escape key is the cancel button, and does nothing where there is none");
        answering({ { "Q", "Yes", escape } }, [&] { question(1); });
        expectEquals(taken(), juce::String("no"), "escape came first");
        answering({ { "Q", "No", escape } }, [&] { question(-1); });
        expectEquals(taken(), juce::String("no"), "only the button counts");
        answering({ { "First", "OK", escape }, { "Ask", u8"キャンセル" } }, [&]
        {
            Notice::warn("First", "text");
            Notice::ask("Ask", "text", "Do it", [&] { chosen.add("done"); });
        });
        expectEquals(taken(), juce::String(), "cancelled");

        beginTest("notices: one that has to be read before going on");
        answering({ { "Wait", "OK", [&] { chosen.add("read"); Notice::info("After", "text"); } }, { "After", "OK" } }, [&]
        {
            Notice::warnAndWait("Wait", "text");
            expectEquals(taken(), juce::String("read"), "waited");
            Notice::warn("Tail", "text");
            dialogs->expect({ "Tail", "OK", {} });
        });

        beginTest("progress: done, failed and cancelled; other actions are blocked meanwhile");
        using Result = ProgressJob::Result;
        bool blocked = false;
        expect(ProgressJob::run("Work", [&](ProgressJob& job) { blocked = ModalTaskGuard::active(); return job.progress(0.5); }) == Result::done);
        expect(blocked && ! ModalTaskGuard::active(), "blocked only while it works");
        expect(ProgressJob::run("Work", [](ProgressJob&) { return false; }) == Result::failed);
        bool stopped = false;
        answering({ { "Work", u8"Cancel" } }, [&]
        {
            const auto r = ProgressJob::run("Work", [&](ProgressJob& job) { while (job.progress(0.1)) juce::Thread::sleep(5); stopped = true; return true; });
            expect(r == Result::cancelled && stopped, "waits until the work has really stopped");
        });
        answering({ { "Work", "Cancel" } }, [&]
        {
            int calls = 0;
            const auto r = ProgressJob::run("Work", [&](ProgressJob& job)
            {
                while (job.progress(0.1)) juce::Thread::sleep(5);
                for (int i = 0; i < 20; ++i) { juce::MessageManager::callSync([&] { ++calls; }); juce::Thread::sleep(10); }
                return true;
            });
            expect(r == Result::cancelled); expectEquals(calls, 20, "the screen keeps answering the work while it stops");
        });
    }

    // ── 歌詞パッド ──
    // プラグインの画面と歌詞パッドは、メイン画面より手前・ほかのアプリを出したら一緒に後ろ
    void testWindowOrder()
    {
        beginTest("plugin windows: in front of the main screen, but not of other apps");
        App a; create(a, projectPath("Order"));
        a.mc.setSize(900, 600);
        a.mc.addToDesktop(juce::ComponentPeer::windowHasTitleBar | juce::ComponentPeer::windowAppearsOnTaskbar);
        a.mc.setVisible(true);
        auto eq = BuiltInFactory::create("utawave.eq"), comp = BuiltInFactory::create("utawave.comp");
        auto& windows = FLOW_GET(a.mc, pluginWindows);
        auto* first = windows.open(*eq); auto* second = windows.open(*comp);
        FLOW_GET(a.mc, lyricsPad).open(); pump(100);
        juce::Component* lyrics = nullptr;
        for (int i = 0; i < juce::TopLevelWindow::getNumTopLevelWindows(); ++i)
            if (auto* w = dynamic_cast<LyricsWindow*>(juce::TopLevelWindow::getTopLevelWindow(i))) lyrics = w;
        expect(first != nullptr && second != nullptr && lyrics != nullptr);
        if (first == nullptr || second == nullptr || lyrics == nullptr) return;
        const auto native = [](juce::Component* c) { return c->getPeer()->getNativeHandle(); };

       #if JUCE_MAC
        const auto check = [&](bool active)
        {
            const juce::String when = active ? " (this app in use)" : " (another app in use)";
            std::vector<int> order;
            for (auto* c : std::initializer_list<juce::Component*> { first, second, lyrics })
            {
                expect(isFloatingNativeWindow(native(c)) == active, "kept in front of other apps only while in use" + when);
                if (! active)
                {
                    juce::String between;   // 動かした結果が OS の一覧に出るまで少し掛かる
                    waitFor([&] { between = foreignWindowsBetween(native(c), native(&a.mc)); return between.isEmpty(); }, 2000);
                    expectEquals(between, juce::String(), "goes behind other apps together with the main screen");
                }
                order.push_back(orderOfNativeWindow(native(c)));
                expect(order.back() >= 0 && order.back() < orderOfNativeWindow(native(&a.mc)), "in front of the main screen" + when);
            }
            return order;
        };
        pretendAppIsActive(true);  const auto before = check(true);
        const auto sorted = [](const std::vector<int>& v) { return std::vector<bool> { v[0] < v[1], v[1] < v[2], v[0] < v[2] }; };
        sendNativeWindowToBack(native(&a.mc)); pump(300);
        pretendAppIsActive(false); expect(sorted(check(false)) == sorted(before), "the order among them stays");
        pretendAppIsActive(false); check(false);
        pretendAppIsActive(true);  expect(sorted(check(true)) == sorted(before), "also when coming back");
       #elif JUCE_WINDOWS
        for (auto* c : std::initializer_list<juce::Component*> { first, second, lyrics })
        {
            expect(isOwnedNativeWindow(native(c), native(&a.mc)), "Windows keeps it above the main screen");
            expect(! isFloatingNativeWindow(native(c)), "not above other apps");
            expect(isOnTaskbar(native(c)), "still on the taskbar, so a minimised one can be found");
        }
       #endif

        beginTest("plugin windows: closing one, then the rest");
        windows.closeFor(eq.get()); pump(30);
       #if JUCE_MAC
        pretendAppIsActive(false); pretendAppIsActive(true);
       #endif
        expect(second->isVisible() && lyrics->isVisible());
        windows.closeAll(); FLOW_GET(a.mc, lyricsPad).close(); pump(30);
       #if JUCE_MAC
        pretendAppIsActive(false);
       #endif
        a.mc.removeFromDesktop();
    }

    void testMasterNumbers()
    {
        beginTest("master: the numbers under the meters follow the sound and go away with it");
        App a; create(a, projectPath("Levels"));
        const auto& master = FLOW_GET(a.mc, masterPanel);
        const auto silent = juce::String::fromUTF8(u8"-∞");
        const auto wav = root.getChildFile("tone.wav"); writeTone(wav, 6.0, 440.0);
        a.importer().dropAudio({ wav }, 0.0, -1); pump(100);
        expect(master.getPeakText() == silent && master.getVuText() == silent, "nothing plays yet");
        a.pressPlay(); a.waitForPosition(1.5);
        expect(waitFor([&] { return master.getPeakText() != silent && master.getVuText() != silent; }, 2000), "numbers while playing");
        const float loudest = juce::jmax(a.engine().getMeters().getPeakHoldL(), a.engine().getMeters().getPeakHoldR());
        expectWithinAbsoluteError(master.getPeakText().getFloatValue(), loudest, 0.6f, "a steady tone: the same as the loudest so far");
        a.pressStop();
        expect(waitFor([&] { return master.getPeakText() == silent && master.getVuText() == silent; }, 6000), "gone after stopping");
    }

    void testLyrics()
    {
        const auto words = jp(u8"一番の歌詞\n<二番> & \"サビ\"\n\n  おわり");
        const auto file = projectPath("Lyrics"), other = projectPath("Other");
        const auto view = [] { return findInWindows<LyricsView>(); };
        const auto editor = [&] { return findPart<juce::TextEditor>(*view()); };

        App a;
        create(a, other);
        create(a, file);

        beginTest("lyrics: the status bar opens and closes the window");
        auto& bar = FLOW_GET(a.mc, statusBar);
        bar.onLyricsClicked(); settle(); expect(view() != nullptr, "opens"); if (view() == nullptr) return;
        bar.onLyricsClicked(); settle(); expect(view() == nullptr, "closes");
        menu(a, 200); expect(view() != nullptr, "opens from the menu"); if (view() == nullptr) return;
        expect(! a.dirty(), "opening changes nothing");

        beginTest("lyrics: what is typed is saved with the song");
        editor()->setText(words, true); settle();
        expect(a.dirty(), "typing marks the song unsaved");
        a.pressSave(); expect(! a.dirty());
        expect(a.mc.openExistingProject(other)); settle();
        expect(view() != nullptr && view()->getText().isEmpty(), "another song: its own (empty) words");
        expect(! a.dirty(), "switching the text is not an edit");
        editor()->setText("B", true); settle(); a.pressSave();
        expect(a.mc.openExistingProject(file)); settle();
        expectEquals(view()->getText().replace("\r", ""), words, "the words come back");
        expect(! a.dirty());

        beginTest("lyrics: a text file saved by an old Japanese editor (Shift_JIS)");
        {
            const juce::TemporaryFile txt(".txt");
            const char sjis[] = "\x89\xcc\x8e\x8c\r\n\x83\x5c\x95\x5c";
            txt.getFile().replaceWithData(sjis, sizeof(sjis) - 1);
            answering({ { u8"歌詞テキストを読み込む", u8"置き換える" } }, [&] { view()->filesDropped({ txt.getFile().getFullPathName() }, 1, 1); });
            settle();
            expectEquals(view()->getText().replace("\r", ""), jp(u8"歌詞\nソ表")); expect(a.dirty());
            editor()->setText(words, true); settle(); a.pressSave();
        }

        beginTest("lyrics: size of the letters");
        press(*view(), "A+"); expectEquals(view()->getFontSize(), LyricsView::kFontStep + AppPreferences {}.lyricsFontSize);
        for (int i = 0; i < 60; ++i) if (auto* b = findButton(*view(), "A+")) b->onClick();
        expectEquals(view()->getFontSize(), LyricsView::kMaxFont, "largest");
        expectEquals(AppPreferences::load().lyricsFontSize, LyricsView::kMaxFont, "remembered");
        for (int i = 0; i < 60; ++i) if (auto* b = findButton(*view(), "A-")) b->onClick();
        expectEquals(view()->getFontSize(), LyricsView::kMinFont, "smallest");
        expect(! a.dirty(), "not a change of the song");

        beginTest("lyrics: locked words cannot be changed");
        const auto txt = root.getChildFile("song.txt"); txt.replaceWithText(jp(u8"ファイルの歌詞"));
        press(*view(), u8"ロック");
        expect(view()->isLocked() && editor()->isReadOnly() && ! findButton(*view(), u8".txt を読み込む")->isEnabled());
        editor()->setCaretPosition(0);
        editor()->keyPressed(juce::KeyPress(juce::KeyPress::deleteKey)); editor()->keyPressed(juce::KeyPress('x', 0, 'x'));
        view()->filesDropped({ txt.getFullPathName() }, 10, 100); settle();
        expectEquals(view()->getText().replace("\r", ""), words, "keys and files are refused");
        expect(! view()->isInterestedInFileDrag({ txt.getFullPathName() }));
        bar.onLyricsClicked(); settle(); bar.onLyricsClicked(); settle();
        expect(view()->isLocked() && view()->getFontSize() == LyricsView::kMinFont, "lock and size stay for the next time");
        expect(AppPreferences::load().lyricsLocked);
        press(*view(), u8"ロック中"); expect(! view()->isLocked() && ! editor()->isReadOnly() && ! AppPreferences::load().lyricsLocked, "unlocked");

        beginTest("lyrics: text files");
        editor()->setText(words, true); settle(); a.pressSave();
        const char* title = u8"歌詞テキストを読み込む";
        const auto drop = [&](const juce::File& f) { view()->filesDropped({ f.getFullPathName() }, 10, 100); };
        expect(! view()->isInterestedInFileDrag({ txt.getFullPathName() }), "words are there: a drop is not offered");
        answering({ { title, u8"キャンセル" } }, [&] { drop(txt); });
        expect(view()->getText().replace("\r", "") == words && ! a.dirty(), "kept");
        answering({ { title, u8"置き換える" } }, [&] { drop(txt); });
        expect(view()->getText() == jp(u8"ファイルの歌詞") && a.dirty(), "replaced");
        editor()->setText({}, true);
        expect(view()->isInterestedInFileDrag({ "/a/b.wav", txt.getFullPathName() }) && ! view()->isInterestedInFileDrag({ "/a/b.wav" }));
        const auto utf16 = root.getChildFile("wide.TXT"); utf16.replaceWithText(jp(u8"ワイド\n歌詞"), true, true);
        drop(utf16); settle(); expectEquals(view()->getText().replace("\r", ""), jp(u8"ワイド\n歌詞"), "UTF-16 file, no question when empty");
        expectEquals(juce::String::fromUTF8(a.settings().lyrics.c_str()).replace("\r", ""), jp(u8"ワイド\n歌詞"));
        const auto huge = root.getChildFile("huge.txt"); huge.replaceWithText(juce::String::repeatedString("a", 1024 * 1024 + 1));
        answering({ { title, "OK" } }, [&] { drop(huge); });
        expect(view()->getText().startsWith(jp(u8"ワイド")), "too large: untouched");
        drop(root.getChildFile("missing.txt")); drop(juce::File(root.getChildFile("tone.wav"))); settle();
        expect(view()->getText().startsWith(jp(u8"ワイド")), "missing or other files: untouched");

        // 確認画面が出ている間に窓を閉じても落ちない
        answering({ { title, u8"置き換える", [&] { bar.onLyricsClicked(); } } }, [&] { drop(txt); });
        expect(view() == nullptr); expect(juce::String::fromUTF8(a.settings().lyrics.c_str()).startsWith(jp(u8"ワイド")), "the closed window changes nothing");
        a.pressSave();
    }

    // ── タップテンポ ──
    void testTapTempo()
    {
        App a; create(a, projectPath("Tap"));
        auto* open = findButton(a.toolbar(), "TAP"); expect(open != nullptr); if (open == nullptr) return;
        TapTempoDialog* d = nullptr;
        const auto show = [&] { open->triggerClick(); settle(); d = findInWindows<TapTempoDialog>(); expect(d != nullptr, "opens"); return d != nullptr; };
        const auto text = [&](int n) { return findPart<juce::Label>(*d, n)->getText(); };   // 0 = 説明 / 1 = BPM / 2 = 回数
        std::vector<double> at;   // 実際に押した時刻。遅いパソコンでは、待つ時間が頼んだより長くなる
        const auto tap = [&](int times, int gapMs)
        {
            for (int i = 0; i < times; ++i) { if (i > 0) juce::Thread::sleep(gapMs); at.push_back(juce::Time::getMillisecondCounterHiRes()); findButton(*d, "TAP")->onClick(); }
        };
        const auto pressed = [&](int taps) { return 60000.0 * (taps - 1) / (at.back() - at[at.size() - (size_t) taps]); };   // 最後の taps 回の BPM
        const auto button = [&](const char* b) { findButton(*d, b)->triggerClick(); settle(); };
        const auto closed = [&] { expect(findInWindows<TapTempoDialog>() == nullptr, "closes"); };
        const auto tempo = [&] { return a.settings().initialBpm; };

        beginTest("tap tempo: the tapped speed becomes the tempo, one undo");
        if (! show()) return;
        expect(text(1) == "--- BPM" && text(2).endsWith("0"));
        tap(1, 0); expect(text(1) == "--- BPM" && text(2).endsWith("1"), "one tap is not a tempo");
        juce::Thread::sleep(400); tap(4, 400);
        const double shown = text(1).getDoubleValue();
        expect(std::abs(shown - pressed(5)) < 3.0 && shown <= 151.0, "tapped at " + juce::String(pressed(5), 1) + ": " + text(1)); expect(text(2).endsWith("5"));
        button("OK"); closed();
        expectEquals(tempo(), shown); expect(shows(a, shown), "the display follows");
        expect(a.dirty());
        a.pressUndo(); expectEquals(tempo(), 120.0); a.pressRedo(); expectEquals(tempo(), shown); a.pressUndo();

        beginTest("tap tempo: nothing changes without two taps or when cancelled");
        a.pressSave();
        if (! show()) return; button("OK"); closed(); expectEquals(tempo(), 120.0);
        if (! show()) return; tap(1, 0); button("OK"); closed(); expectEquals(tempo(), 120.0);
        if (! show()) return; tap(3, 300); button("Cancel"); closed(); expectEquals(tempo(), 120.0);
        if (! show()) return; tap(3, 300); d->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)); settle(); closed(); expectEquals(tempo(), 120.0);
        if (! show()) return; tap(3, 300); findButton(*d, "Reset")->onClick(); expect(text(1) == "--- BPM" && text(2).endsWith("0")); button("OK"); closed(); expectEquals(tempo(), 120.0);
        expect(! a.dirty(), "still the saved song");

        beginTest("tap tempo: limits, long rests and many taps");
        if (! show()) return;
        tap(12, 20); expectEquals(text(1), juce::String("300 BPM"), "too fast is limited"); expect(text(2).endsWith("8"), "the last 8 taps count");
        juce::Thread::sleep(2100); tap(1, 0); expect(text(1) == "--- BPM" && text(2).endsWith("1"), "after a rest it starts over");
        juce::Thread::sleep(600); tap(1, 0); const double slow = text(1).getDoubleValue(); expect(std::abs(slow - pressed(2)) < 3.0 && slow <= 101.0, "tapped at " + juce::String(pressed(2), 1) + ": " + text(1));
        d->keyPressed(juce::KeyPress(juce::KeyPress::returnKey)); settle(); closed(); expectEquals(tempo(), slow, "return means OK");

        beginTest("tap tempo: while recording the tempo stays");
        a.arm(a.addTrack()); a.pressRecord(); expect(waitFor([&] { return a.recording(); }));
        if (! show()) return; tap(3, 300); button("OK"); closed(); expectEquals(tempo(), slow); expect(shows(a, slow), "the display goes back");
        a.pressStop(); expect(waitFor([&] { return ! a.recording(); }));
    }

    // ── プラグイン管理 ──
    void testPluginManager()
    {
        App a; create(a, projectPath("Plugins"));
        auto& pm = FLOW_GET(a.mc, pluginManager);
        auto& list = pm.getKnownPluginListRW();
        const auto fill = [&]
        {
            list.clear();
            struct P { const char *name, *category, *maker; };
            for (auto& p : { P { "Beta", "Fx|EQ", "Zeta Audio" }, { "alpha", "Instrument", "Mid" }, { "Gamma", "Fx|Delay", "Acme" }, { "delta", "Fx|EQ", "Acme" } })
            {
                juce::PluginDescription d;
                d.name = p.name; d.category = p.category; d.manufacturerName = p.maker; d.pluginFormatName = "VST3";
                d.fileOrIdentifier = root.getChildFile(juce::String(p.name) + ".vst3").getFullPathName(); d.uniqueId = juce::String(p.name).hashCode();
                list.addType(d);
            }
            pm.save();
        };
        fill();
        const auto folder = root.getChildFile("Scan here"); folder.createDirectory();
        pm.setSearchPathsForFormat("VST3", juce::FileSearchPath(folder.getFullPathName()));   // この Mac の本物のプラグインは調べない

        menu(a, 7);
        auto* d = findInWindows<PluginManagerDialog>(); expect(d != nullptr, "opens"); if (d == nullptr) return;
        auto* table = findPart<juce::TableListBox>(*d);
        const auto stored = [&] { PluginManager other; other.load(); return other.getKnownPluginList().getNumTypes(); };
        // 並び順は、1 行ずつ選んで消した時に無くなるものの名前で確かめる
        const auto order = [&]
        {
            juce::StringArray names;
            while (list.getNumTypes() > 0 && names.size() < 10)
            {
                const auto before = list.getTypes();
                table->selectRow(0); d->deleteKeyPressed(0);
                for (auto& t : before) if (list.getTypeForIdentifierString(t.createIdentifierString()) == nullptr) names.add(t.name);
            }
            fill(); d->sortOrderChanged(1, true);
            return names.joinIntoString(" ");
        };

        beginTest("plugin manager: the list and its order");
        expectEquals(d->getNumRows(), 4);
        expectEquals(order(), juce::String("alpha Beta delta Gamma"), "by name, upper and lower case mixed");
        d->sortOrderChanged(1, false); expectEquals(order(), juce::String("Gamma delta Beta alpha"));
        d->sortOrderChanged(3, true);  expectEquals(order(), juce::String("Gamma Beta delta alpha"), "by category, then name");
        d->sortOrderChanged(4, true);  expectEquals(order(), juce::String("delta Gamma alpha Beta"), "by maker, then name");
        for (int row = -1; row < 6; ++row) for (int col = 0; col < 6; ++col) { juce::Image i(juce::Image::ARGB, 100, 20, true); juce::Graphics g(i); d->paintCell(g, row, col, 100, 20, false); }
        expect(d->createComponentSnapshot(d->getLocalBounds()).isValid());

        beginTest("plugin manager: remove and clear");
        press(*d, u8"選択を削除"); expectEquals(list.getNumTypes(), 4, "nothing selected, nothing removed");
        table->selectRow(1);
        press(*d, u8"選択を削除"); expectEquals(list.getNumTypes(), 3); expectEquals(d->getNumRows(), 3);
        expectEquals(stored(), 3, "also in the saved list");
        press(*d, u8"リストをクリア"); expectEquals(list.getNumTypes(), 0); expectEquals(stored(), 0);

        beginTest("plugin manager: scanning an empty folder");
        const auto idle = [&] { return findButton(*d, u8"プラグインをスキャン")->isEnabled() && ! pm.isScanning(); };
        const auto status = [&] { return findPart<juce::Label>(*d, 1)->getText(); };
        press(*d, u8"プラグインをスキャン"); expect(waitFor(idle, 20000), "finishes");
        expectEquals(status(), jp(u8"スキャン完了")); expect(! findButton(*d, u8"停止")->isVisible());

        beginTest("plugin manager: one that crashes is named, the others are found, all can be tried again");
        const auto put = [&](std::initializer_list<const char*> names) { folder.deleteRecursively(); for (auto* n : names) folder.getChildFile(juce::String(n) + ".vst3").createDirectory(); };
        put({ "Crash A", "Empty", "Good B", "Good Z" });
        for (auto* b : { u8"プラグインをスキャン", u8"プラグインをスキャン", u8"全て再スキャン" })
        {
            press(*d, b); expect(waitFor(idle, 20000), "finishes");
            expect(status().contains("Crash A") && ! status().contains("Good") && ! status().contains("Empty"), status());
            expectEquals(list.getNumTypes(), 2); expectEquals(d->getNumRows(), 2); expectEquals(stored(), 2);
        }
        folder.getChildFile("Crash A.vst3").deleteRecursively(); folder.getChildFile("Good Z.vst3").deleteRecursively();
        press(*d, u8"全て再スキャン"); expect(waitFor(idle, 20000));
        expectEquals(status(), jp(u8"スキャン完了"), "nothing is broken any more"); expectEquals(list.getNumTypes(), 1, "the removed one is gone from the list");

        beginTest("plugin manager: stopping while a plugin does not answer");
        put({ "Hang A", "Good B" });
        findButton(*d, u8"全て再スキャン")->onClick(); pump(700);
        expect(pm.isScanning() && ! findButton(*d, u8"選択を削除")->isEnabled() && findButton(*d, u8"停止")->isVisible());
        d->deleteKeyPressed(0);
        const auto stopTime = juce::Time::getMillisecondCounter();
        findButton(*d, u8"停止")->onClick(); expect(waitFor(idle, 20000), "stops");
        expect(juce::Time::getMillisecondCounter() - stopTime < 5000, "without waiting for the plugin");
        expect(pm.getSkippedPluginNames().isEmpty(), "stopped by hand: not marked as broken");

        beginTest("plugin manager: the scanner itself cannot start");
        const auto closeWhileScanning = [&]
        {
            menu(a, 7); d = findInWindows<PluginManagerDialog>(); expect(d != nullptr); if (d == nullptr) return;
            findButton(*d, u8"全て再スキャン")->onClick(); pump(300); expect(pm.isScanning());
            d->findParentComponentOfClass<juce::DialogWindow>()->exitModalState(0);
            expect(waitFor([] { return findInWindows<PluginManagerDialog>() == nullptr; }, 40000)); settle();
            expect(! pm.isScanning(), "nothing keeps running");
        };
        const auto blocked = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("UtawaveFlowNoScanner"); blocked.create();
        put({ "One", "Two", "Three", "Four" });
        {
            ScannerWatch watch(12000);   // 「切れた」の知らせの途中で、検索のスレッドに追いつかせる
            findButton(*d, u8"全て再スキャン")->onClick(); expect(waitFor(idle, 60000), "does not wait again for each plugin");
            expect(watch.released > 0); expectEquals(watch.unsafe.load(), 0, "not thrown away while the screen is being told");
        }
        expectEquals(status(), jp(u8"スキャン完了"), "the plugins are not to blame");
        d->findParentComponentOfClass<juce::DialogWindow>()->exitModalState(0); settle();
        blocked.deleteFile();

        beginTest("plugin manager: closing the window while it works");
        put({ "Hang A", "Good B" }); closeWhileScanning();
    }

    // ── MIDI の取り込み ──
    // 90 BPM・3/4 → 3 小節目から 4/4・120 BPM / 歌 (ch1) とドラム (ch10) / マーカー 2 つ
    juce::File writeSong()
    {
        juce::MidiFile m; m.setTicksPerQuarterNote(480);
        juce::MidiMessageSequence head, voice, drums;
        const auto at = [](juce::MidiMessage msg, double tick) { msg.setTimeStamp(tick); return msg; };
        head.addEvent(at(juce::MidiMessage::tempoMetaEvent(666667), 0)); head.addEvent(at(juce::MidiMessage::timeSignatureMetaEvent(3, 4), 0));
        head.addEvent(at(juce::MidiMessage::tempoMetaEvent(500000), 2880)); head.addEvent(at(juce::MidiMessage::timeSignatureMetaEvent(4, 4), 2880));
        head.addEvent(at(juce::MidiMessage::textMetaEvent(6, "A"), 0)); head.addEvent(at(juce::MidiMessage::textMetaEvent(6, "Hook"), 2880));
        voice.addEvent(at(juce::MidiMessage::textMetaEvent(3, "Voice"), 0)); drums.addEvent(at(juce::MidiMessage::textMetaEvent(3, "Drums"), 0));
        for (int i = 0; i < 8; ++i)
        {
            voice.addEvent(at(juce::MidiMessage::noteOn(1, 60 + i, (juce::uint8) 100), i * 480)); voice.addEvent(at(juce::MidiMessage::noteOff(1, 60 + i), i * 480 + 400));
            drums.addEvent(at(juce::MidiMessage::noteOn(10, 36, (juce::uint8) 90), i * 480));     drums.addEvent(at(juce::MidiMessage::noteOff(10, 36), i * 480 + 100));
        }
        m.addTrack(head); m.addTrack(voice); m.addTrack(drums);
        const auto f = root.getChildFile("song.mid"); f.deleteFile();
        juce::FileOutputStream os(f); m.writeTo(os, 1);
        return f;
    }
    void testMidiImport()
    {
        App a; const auto file = projectPath("Midi"); create(a, file); a.addTrack(); a.pressSave();
        const auto song = writeSong();
        const auto state = [&] { a.saveTo(file); return songState(file); };
        const auto before = state(); const double bpm0 = a.settings().initialBpm;
        MidiImportDialog* d = nullptr;
        const auto open = [&](double at = -1.0) { a.importer().openMidi(song, at); settle(); d = findInWindows<MidiImportDialog>(); expect(d != nullptr, "opens"); return d != nullptr; };
        const auto button = [&](const char* b) { press(*d, b); expect(findInWindows<MidiImportDialog>() == nullptr, "closes"); };
        const auto boxes = [&] { std::vector<juce::ToggleButton*> v; for (auto* b : allParts<juce::ToggleButton>(*d)) if (b->getButtonText().isEmpty()) v.push_back(b); return v; };   // トラックの行
        const auto set = [&](const char* text, bool on) { findButton(*d, text)->setToggleState(on, juce::sendNotificationSync); };
        const auto midiTracks = [&] { std::vector<Track*> v; for (int i = 0; i < a.tracks().getTrackCount(); ++i) if (a.tracks().getTrack(i)->isMidiTrack()) v.push_back(a.tracks().getTrack(i)); return v; };
        const auto undoAll = [&](const char* what)
        {
            const auto after = state(); a.pressUndo(); settle(); expectEquals(firstDifference(before, state()), juce::String(), juce::String("undo: ") + what);
            a.pressRedo(); settle(); expectEquals(firstDifference(after, state()), juce::String(), juce::String("redo: ") + what); a.pressUndo(); settle();
        };

        beginTest("midi import: cancelled or nothing chosen");
        if (! open()) return;
        expect(boxes().size() == 2 && boxes()[0]->getToggleState() && ! boxes()[1]->getToggleState(), "drums are not chosen at first");
        button(u8"キャンセル"); expectEquals(firstDifference(before, state()), juce::String());
        if (! open()) return; boxes()[0]->setToggleState(false, juce::sendNotificationSync); button(u8"読み込み"); expectEquals(firstDifference(before, state()), juce::String());

        beginTest("midi import: at the beginning, with tempo, meter and markers");
        a.seek(4.0);
        if (! open()) return; button(u8"読み込み");
        expectEquals((int) midiTracks().size(), 1); if (midiTracks().empty()) return;
        auto* t = midiTracks()[0]; expect(t->getName() == "Voice" && t->getMidiClipCount() == 1);
        auto* clip = t->getMidiClip(0); expect(clip->getStartPosition() == 0.0 && clip->getChannel() == 0 && clip->getSequence().getNumEvents() >= 16);
        expectWithinAbsoluteError(a.settings().initialBpm, 90.0, 0.01); expect(shows(a, 90.0), "display");
        const auto beats = [&](int bar) { int n = 0, d2 = 0; a.settings().getMeterAtBar(bar, n, d2); return n; };
        expectEquals(beats(1), 3); expectEquals(beats(3), 4);
        expectWithinAbsoluteError(a.settings().bpmAtTime(5.0), 120.0, 0.01); expectEquals((int) a.timeline().getMarkers().size(), 2);
        undoAll("whole song"); expectEquals(a.settings().initialBpm, bpm0);

        beginTest("midi import: at the play position, notes only");
        if (! open()) return;
        for (auto* b : boxes()) b->setToggleState(true, juce::sendNotificationSync);
        set(u8"現在の再生位置に配置", true); expect(! findButton(*d, u8"先頭に配置")->getToggleState(), "one of the two");
        set(u8"マーカーも取り込む", false); set(u8"テンポ・拍子も取り込む", false); button(u8"読み込み");
        expectEquals((int) midiTracks().size(), 2);
        for (auto* m : midiTracks()) expectWithinAbsoluteError(m->getMidiClip(0)->getStartPosition(), 4.0, 1.0e-6);
        if (midiTracks().size() == 2) expect(midiTracks()[1]->getMidiClip(0)->getChannel() == 9);
        expect(a.settings().initialBpm == bpm0 && a.timeline().getMarkers().empty()); undoAll("notes only");

        beginTest("midi import: dropped on the timeline, markers move along");
        if (! open(2.0)) return; set(u8"現在の再生位置に配置", true); set(u8"テンポ・拍子も取り込む", false); button(u8"読み込み");
        expectWithinAbsoluteError(midiTracks()[0]->getMidiClip(0)->getStartPosition(), 2.0, 1.0e-6);
        expect(a.timeline().getMarkers().size() == 2); if (a.timeline().getMarkers().size() == 2) { expectWithinAbsoluteError(a.timeline().getMarkers()[0].time, 2.0, 0.001); expectWithinAbsoluteError(a.timeline().getMarkers()[1].time, 6.0, 0.001); }
        undoAll("dropped");

        beginTest("midi import: while recording the tempo stays");
        a.seek(0.0); a.arm(a.tracks().getTrack(0)); a.pressRecord(); expect(waitFor([&] { return a.recording(); }));
        if (open()) button(u8"読み込み");
        expect(a.recording() && a.settings().initialBpm == bpm0, "still recording, same tempo"); expectEquals((int) midiTracks().size(), 1);
        a.pressStop(); expect(waitFor([&] { return ! a.recording(); })); expectGapless(fileOf(mainClip(a.tracks().getTrack(0))));

        beginTest("midi import: a broken file");
        const auto bad = root.getChildFile("bad.mid"); bad.replaceWithText("this is not midi");
        const int n = a.tracks().getTrackCount();
        answering({ { u8"読み込み失敗", "OK" } }, [&] { a.importer().openMidi(bad, -1.0); });
        expectEquals(a.tracks().getTrackCount(), n);
    }
};
static const auto smallWindowTests = SmallWindowTests::all();

// 前のテストが変えた設定が、次のテストに残らないか
struct FreshStartTest : FlowTest
{
    FreshStartTest() : FlowTest("fresh start") {}
    void runTest() override
    {
        beginTest("settings, language and scale of the test before are gone");
        const auto language = Localisation::getSavedLanguage();
        const auto other = language == Localisation::Language::Korean ? Localisation::Language::English : Localisation::Language::Korean;
        AppPreferences p; p.lyricsFontSize += 7; p.save();
        Localisation::saveLanguage(other);
        juce::Desktop::getInstance().setGlobalScaleFactor(1.5f);
        expect(Localisation::getSavedLanguage() == other && AppPreferences::load().lyricsFontSize == p.lyricsFontSize, "changed");

        shutdown(); initialise();
        beginTest("the next test");
        expect(Localisation::getSavedLanguage() == language, "language");
        expectEquals(AppPreferences::load().lyricsFontSize, AppPreferences {}.lyricsFontSize);
        expectEquals(juce::Desktop::getInstance().getGlobalScaleFactor(), 1.0f);
    }
};
static FreshStartTest freshStartTest;
