// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 右クリックなどで出るメニューのテスト。本物の画面でメニューを開き、項目を文字で選んで、
//   ・出ている項目 / 選べない項目 / 印の付いた項目が、その時の状態に合っている
//   ・選んだとおりに変わり、1 回の「元に戻す」で元どおり、「やり直し」でまた同じになる
// を確かめる。項目を足したら一覧の期待値が合わなくなるので、ここにも足すこと。

#include "FlowCommon.h"
#include "../../Source/Audio/LufsMeter.h"
#include "../../Source/VST/PluginChain.h"
#include "../../Source/UI/PianoRollEditor.h"

namespace peek
{
    FLOW_EXPOSE(masterPanel,        MasterPanel MainComponent::*)
    FLOW_EXPOSE(moveTracksToFolder, void (MainComponent::*)(const std::vector<int>&, int))
    FLOW_EXPOSE(getMenuForIndex,    juce::PopupMenu (MainComponent::*)(int, const juce::String&))
    FLOW_EXPOSE(menuItemSelected,   void (MainComponent::*)(int, int))

   #define MENU_EXPOSE(Class, name, ...) \
    struct Class##name##Tag { using type = __VA_ARGS__; friend type access(Class##name##Tag); }; \
    template struct Expose<Class##name##Tag, &Class::name>;
    MENU_EXPOSE(InsertRack, fxChips, juce::OwnedArray<juce::TextButton> InsertRack::*)
    MENU_EXPOSE(PianoRollEditor, timeToX, int (PianoRollEditor::*)(double) const)
    MENU_EXPOSE(PianoRollEditor, pitchToY, int (PianoRollEditor::*)(int) const)
    MENU_EXPOSE(TransportBar, snapBtn, juce::TextButton TransportBar::*)
    MENU_EXPOSE(TransportBar, countInBtn, juce::TextButton TransportBar::*)
    MENU_EXPOSE(TransportBar, preRollBtn, juce::TextButton TransportBar::*)
}
#define MENU_GET(object, Class, name) ((object).*access(peek::Class##name##Tag{}))

namespace { constexpr int kCmdKey = juce::ModifierKeys::commandModifier, kShiftKey = juce::ModifierKeys::shiftModifier; }

class ContextMenuTests : public FlowTest
{
public:
    ContextMenuTests(const char* name, void (ContextMenuTests::*what)()) : FlowTest(name), run(what) {}
    void runTest() override { (this->*run)(); }

    // 名前で絞って同時に動かせるように、まとまりごとに分けてある
    static std::vector<std::unique_ptr<ContextMenuTests>> all()
    {
        std::vector<std::unique_ptr<ContextMenuTests>> v;
        const auto add = [&](const char* name, void (ContextMenuTests::*what)()) { v.push_back(std::make_unique<ContextMenuTests>(name, what)); };
        add("menus of clips", &ContextMenuTests::testClipMenu);
        add("menus: sound of clips", &ContextMenuTests::testClipSound);
        add("menus of tracks", &ContextMenuTests::testTrackMenu);
        add("menus of plugins", &ContextMenuTests::testPluginMenus);
        add("menus of midi", &ContextMenuTests::testMidiMenus);
        add("menus of the ruler", &ContextMenuTests::testRulerMenus);
        add("menus of buttons", &ContextMenuTests::testSettingsMenus);
        add("menu bar", &ContextMenuTests::testMenuBar);
        add("menus left open", &ContextMenuTests::testClosingWithAnOpenMenu);
        return v;
    }

private:
    void (ContextMenuTests::*run)();
    juce::File file;
    App* app {};

    // ボーカル (1〜4 秒 + テイク) / ガイド (0〜2 秒と 2〜4 秒が接する) / フォルダとその中 / MIDI
    enum { Vocal, Guide, Folder, Child, Midi };
    juce::File audio(const juce::String& name) { return file.getParentDirectory().getChildFile("Audio").getChildFile(name); }
    void build(App& a, const juce::String& name)
    {
        app = &a;
        file = projectPath(name);
        create(a, file);
        for (int i = 0; i < 3; ++i) writeTone(audio("tone" + juce::String(i) + ".wav"), 6.0, 300.0 + 100.0 * i);
        auto* vocal = a.addTrack();
        vocal->addClipToLane0(audio("tone0.wav"), 1.0, 3.0);
        vocal->ensureLane(1)->addClip(audio("tone1.wav"), 1.0, 3.0, vocal->getFormatManager(), vocal->getThumbnailCache());
        auto* guide = a.addTrack();
        guide->addClipToLane0(audio("tone2.wav"), 0.0, 2.0);
        guide->addClipToLane0(audio("tone0.wav"), 2.0, 2.0)->setFileOffset(1.0);
        a.headers().onAddFolderTrack();
        a.addTrack();
        a.headers().onAddMidiTrack();
        FLOW_GET(a.mc, moveTracksToFolder)({ Child }, Folder);
        for (int i = 0; i < 2; ++i)
        {
            auto* c = track(Midi)->addMidiClip(4.0 * i, 2.0);
            c->getSequence().addEvent(juce::MidiMessage::noteOn(1, 60 + i, (juce::uint8) 100), 0.57);
            c->getSequence().addEvent(juce::MidiMessage::noteOff(1, 60 + i), 0.97);
            c->getSequence().updateMatchedPairs();
        }
        vocal->setLanesCollapsed(false);
        a.headers().refresh();
        a.undo().clearUndoHistory();
        a.saveTo(file);
        pump(40);
    }
    Track* track(int i) { return app->tracks().getTrack(i); }
    AudioClip* clip(int t, int n = 0, int lane = 0) { const auto c = sortedClips(track(t), lane); return n < (int) c.size() ? c[(size_t) n] : nullptr; }
    juce::String state() { app->saveTo(file); return songState(file); }

    void undoRedo(const char* what, const juce::String& before)
    {
        const auto after = state();
        expect(before != after, juce::String(what) + ": nothing changed");
        app->pressUndo();
        expect(state() == before, juce::String(what) + ": undo " + firstDifference(before, state()));
        app->pressRedo();
        expect(state() == after, juce::String(what) + ": redo " + firstDifference(after, state()));
        app->pressUndo();
        pump(20);
    }
    // メニューを開いて選び、結果を見て、元に戻せることまで確かめる
    void edits(const char* what, std::function<void()> open, std::vector<juce::String> path, std::function<void()> check)
    {
        const auto before = state();
        open();
        expect(Menu::choose(path), juce::String(what) + ": cannot be chosen");
        if (check) check();
        undoRedo(what, before);
    }
    void items(const char* what, std::function<void()> open, const juce::StringArray& expected)
    {
        open();
        const auto got = Menu::text();
        expect(got == expected.joinIntoString("\n"), juce::String(what) + ": the menu has\n" + got);
    }
    void noChange(const char* what, std::function<void()> action)
    {
        const auto before = state();
        const int undoable = app->undo().getNumActionsInCurrentTransaction();
        action();
        expect(state() == before, juce::String(what) + ": changed " + firstDifference(before, state()));
        expectEquals(app->undo().getNumActionsInCurrentTransaction(), undoable, juce::String(what) + ": an empty step in the undo history");
    }

    // ── タイムラインのクリップ ──
    juce::Point<int> on(double startSec, double endSec, int t, int lane = 0)
    {
        auto& tv = app->timeline();
        const double pps = tv.getHorizontalZoom() * app->settings().initialBpm / 60.0;
        return { (int) ((startSec + endSec) * 0.5 * pps - tv.getScrollX()),
                 tv.getRuler().getDesiredHeight() + app->tracks().getTrackY(t) - tv.getScrollY() + track(t)->getLaneTop(lane) + track(t)->getLaneRowHeight(lane) * 3 / 4 };
    }
    juce::Point<int> on(int t, int n = 0, int lane = 0) { auto* c = clip(t, n, lane); return on(c->getStartPosition(), c->getEndPosition(), t, lane); }
    void openClip(int t, int n = 0, int lane = 0) { rightClickAt(app->timeline(), on(t, n, lane)); }
    void select(int t, int n = 0, int mods = 0) { clickAt(app->timeline(), on(t, n), mods); }
    void clearSelection() { app->timeline().clearSelectionsAfterExternalEdit(); app->timeline().setSelectionRange(0.0, 0.0, false); }

    void testClipMenu()
    {
        App a; build(a, "ClipMenu");
        auto& tv = a.timeline();

        beginTest("clip menu: the items");
        const juce::StringArray plain { "Clip Colour >", jp(u8"(クリップ結合 (Consolidate))"), jp(u8"無音区間をカット..."), jp(u8"テンポを検出"),
                                        jp(u8"ラウドネスを ") + juce::String(a.settings().loudnessTargetLufs, 1) + jp(u8" LUFS に合わせる"), jp(u8"キーを変更... >"), "ARA >", jp(u8"削除") };
        items("one clip", [&] { openClip(Vocal); }, plain);
        items("a take", [&] { openClip(Vocal, 0, 1); }, plain);
        openClip(Vocal, 0, 1); expect(! Menu::choose({ "ARA", jp(u8"テイクレーンでは使えません") }), "ARA is not for takes");
        tv.setSelectionFocus(Guide, 0); tv.setSelectionRange(1.9, 2.1, true);
        auto withFade = plain; withFade.insert(2, jp(u8"クロスフェードを描く"));
        items("a range over a joint", [&] { openClip(Guide); }, withFade);
        tv.setSelectionRange(0.5, 1.0, true);
        items("a range without a joint", [&] { openClip(Guide); }, plain);
        clearSelection();

        beginTest("clip menu: closing it without choosing changes nothing");
        noChange("close", [&] { openClip(Vocal); Menu::text(); });

        beginTest("clip colour");
        const char* names[] = { "Blue", "Green", "Red", "Orange", "Purple", "Cyan", "Pink", "Steel" };
        const juce::uint32 colours[] = { 0xff3a6ea5, 0xff5aa55a, 0xffa55a5a, 0xffa5925a, 0xff7a5aa5, 0xff5a9ea5, 0xffa55a92, 0xff5a7aa5 };
        for (int i = 0; i < 8; ++i)
            edits(names[i], [&] { openClip(Vocal); }, { "Clip Colour", names[i] }, [&] { expect(clip(Vocal)->getColour() == juce::Colour(colours[i]) && clip(Vocal)->hasCustomColour()); });
        edits("two clips at once", [&] { select(Vocal); select(Guide, 1, kShiftKey); openClip(Vocal); }, { "Clip Colour", "Red" }, [&]
        {
            expect(clip(Vocal)->hasCustomColour() && clip(Guide, 1)->hasCustomColour() && ! clip(Guide, 0)->hasCustomColour(), "just the selected ones");
        });
        edits("a clip outside the selection", [&] { select(Vocal); select(Guide, 1, kShiftKey); openClip(Guide, 0); }, { "Clip Colour", "Red" }, [&]
        {
            expect(! clip(Vocal)->hasCustomColour() && ! clip(Guide, 1)->hasCustomColour() && clip(Guide, 0)->hasCustomColour(), "only the one clicked");
        });

        beginTest("join, crossfade, delete");
        edits("join", [&] { select(Guide, 0); select(Guide, 1, kShiftKey); openClip(Guide, 0); }, { jp(u8"クリップ結合") }, [&]
        {
            expectEquals(clipCount(track(Guide), 0), 1);
            expectWithinAbsoluteError(clip(Guide)->getDuration(), 4.0, 0.01);
        });
        edits("crossfade", [&] { clearSelection(); tv.setSelectionFocus(Guide, 0); tv.setSelectionRange(1.8, 2.2, true); openClip(Guide); }, { jp(u8"クロスフェードを描く") }, [&]
        {
            expect(clip(Guide, 0)->getEndPosition() > clip(Guide, 1)->getStartPosition() + 0.02, "they overlap");
        });
        clearSelection();
        edits("delete", [&] { openClip(Guide, 1); }, { jp(u8"削除") }, [&] { expectEquals(clipCount(track(Guide), 0), 1); expect(fileOf(clip(Guide)).getFileName() == "tone2.wav", "the right one"); });
        edits("delete a take", [&] { openClip(Vocal, 0, 1); }, { jp(u8"削除") }, [&] { expectEquals(clipCount(track(Vocal), 0), 1); expectEquals(takeCount(track(Vocal)), 0); });
        edits("delete the selected ones", [&] { select(Vocal); select(Guide, 0, kShiftKey); openClip(Guide, 0); }, { jp(u8"削除") }, [&] { expectEquals(clipCount(track(Vocal), 0), 0); expectEquals(clipCount(track(Guide), 0), 1); });

        beginTest("the clip disappears while its menu is open");
        clearSelection();
        openClip(Guide, 1);
        expect(Menu::choose({ jp(u8"削除") }, [&] { track(Guide)->getLane(0)->clips.pop_back(); }));   // 並びの最後 = 2〜4 秒のクリップ
        expectEquals(clipCount(track(Guide), 0), 1, "the other clip is left alone");
    }

    double lufs(AudioClip* c, Track* t) { return LufsMeter::measureFileSegment(c->getFile(), t->getFormatManager(), c->getFileOffset(), c->getDuration(), c->getGain()); }

    void testClipSound()
    {
        App a; build(a, "ClipSound");
        auto& tv = a.timeline();
        const auto openVocal = [&] { openClip(Vocal); };

        beginTest("match the loudness of a clip");
        const auto loud = jp(u8"ラウドネスを ");
        const auto before = state();
        answering({ { u8"ラウドネス調整", u8"適用" } }, [&] { openVocal(); expect(Menu::choose({ loud })); });
        expectWithinAbsoluteError(lufs(clip(Vocal), track(Vocal)), (double) a.settings().loudnessTargetLufs, 0.1);
        undoRedo("loudness", before);
        noChange("cancel", [&] { answering({ { u8"ラウドネス調整", u8"キャンセル" } }, [&] { openVocal(); Menu::choose({ loud }); }); });

        beginTest("detect the tempo");
        {
            juce::AudioBuffer<float> b(1, (int) (kSr * 12.0));   // 150 BPM の拍
            for (int i = 0; i < b.getNumSamples(); ++i)
            {
                const double t = std::fmod(i / kSr, 60.0 / 150.0);
                b.setSample(0, i, t < 0.025 ? 0.8f * (float) (std::sin(t * 6000.0) * (1.0 - t / 0.025)) : 0.0f);
            }
            std::unique_ptr<juce::OutputStream> os = std::make_unique<juce::FileOutputStream>(audio("beat.wav"));
            juce::WavAudioFormat wav;
            auto w = wav.createWriterFor(os, juce::AudioFormatWriterOptions{}.withSampleRate(kSr).withNumChannels(1).withBitsPerSample(24));
            w->writeFromAudioSampleBuffer(b, 0, b.getNumSamples());
        }
        {
            juce::AudioBuffer<float> b(1, (int) (kSr * 6.0)); b.clear();   // 声 1 秒・無音 1 秒のくり返し
            for (int i = 0; i < b.getNumSamples(); ++i) if (std::fmod(i / kSr, 2.0) < 1.0) b.setSample(0, i, 0.4f * (float) std::sin(i * 0.05));
            std::unique_ptr<juce::OutputStream> os = std::make_unique<juce::FileOutputStream>(audio("phrases.wav"));
            juce::WavAudioFormat wav;
            auto w = wav.createWriterFor(os, juce::AudioFormatWriterOptions{}.withSampleRate(kSr).withNumChannels(1).withBitsPerSample(24));
            w->writeFromAudioSampleBuffer(b, 0, b.getNumSamples());
        }
        writeTone(audio("silent.wav"), 6.0, 0.0);
        auto* beat = a.addTrack(); auto* silent = a.addTrack();
        const int Beat = a.tracks().indexOf(beat), Silent = a.tracks().indexOf(silent);
        beat->addClipToLane0(audio("beat.wav"), 0.0, 12.0); silent->addClipToLane0(audio("silent.wav"), 0.0, 6.0);
        a.undo().clearUndoHistory(); a.headers().refresh();
        tv.scrollTrackIntoView(Silent);
        const auto tempo = jp(u8"テンポを検出");
        noChange("cancel", [&] { answering({ { u8"テンポ検出", u8"キャンセル" } }, [&] { openClip(Beat); expect(Menu::choose({ tempo })); }); });
        answering({ { u8"テンポ検出", u8"適用" } }, [&] { openClip(Beat); Menu::choose({ tempo }); });
        expectWithinAbsoluteError(a.settings().initialBpm, 150.0, 1.0);
        a.pressUndo(); expectEquals(a.settings().initialBpm, 120.0);
        noChange("no beat to find", [&] { answering({ { u8"テンポ検出", "OK" } }, [&] { openClip(Silent); expect(Menu::choose({ tempo })); }); });
        noChange("no loudness to match", [&] { answering({ { u8"ラウドネス測定", "OK" } }, [&] { openClip(Silent); expect(Menu::choose({ loud })); }); });
        tv.scrollTrackIntoView(Vocal);

        beginTest("cut the silence");
        auto* c = clip(Vocal);
        c->setFile(audio("phrases.wav")); c->setFileOffset(0.0); c->setDuration(6.0);
        a.undo().clearUndoHistory();
        const auto stripWindow = [] { return dynamic_cast<juce::DialogWindow*>(findWindow(jp(u8"無音区間をカット"))); };
        const auto openStrip = [&]
        {
            openVocal(); expect(Menu::choose({ jp(u8"無音区間をカット") }));
            expect(waitFor([&] { return stripWindow() != nullptr; }), "the window opens");
            return stripWindow();
        };
        noChange("cancel", [&] { if (auto* w = openStrip()) findButton(*w, u8"キャンセル")->triggerClick(); expect(waitFor([&] { return stripWindow() == nullptr; }), "closes"); });
        const auto whole = state();
        if (auto* w = openStrip())
        {
            const auto sliders = allParts<juce::Slider>(*w);
            expectEquals((int) sliders.size(), 5);
            sliders[2]->setValue(100.0, juce::sendNotificationSync); sliders[3]->setValue(200.0, juce::sendNotificationSync);
            findButton(*w, u8"適用")->triggerClick();
        }
        expect(waitFor([&] { return stripWindow() == nullptr; }), "closes");
        expectEquals(clipCount(track(Vocal), 0), 3, "three phrases");
        if (clipCount(track(Vocal), 0) == 3)
        {
            expectWithinAbsoluteError(clip(Vocal, 1)->getStartPosition(), 1.0 + 2.0 - 0.1, 0.02, "100 ms before the phrase");
            expectWithinAbsoluteError(clip(Vocal, 1)->getEndPosition(), 1.0 + 3.0 + 0.2, 0.02, "200 ms after it");
        }
        undoRedo("cut silence", whole);

        beginTest("change the key");
        const auto key = jp(u8"キーを変更...");
        const auto semis = [](int n) { return (n > 0 ? "+" : "") + juce::String(n) + jp(u8" 半音"); };
        openClip(Guide); expect(Menu::text({ key }).contains("*" + jp(u8"0 (元の音程)")), "a mark on the original key");
        edits("+2", [&] { openClip(Guide); }, { key, semis(2) }, [&] { expect(fileOf(clip(Guide)).getFileName() == "tone2_pitch+2.wav", fileOf(clip(Guide)).getFileName()); });
        edits("+2 again, already made", [&] { openClip(Guide); }, { key, semis(2) + jp(u8"  ★") }, [&] { expect(fileOf(clip(Guide)).getFileName() == "tone2_pitch+2.wav"); });
        openClip(Guide); Menu::choose({ key, semis(2) });
        edits("+2 to -3: from the original", [&] { openClip(Guide); }, { key, semis(-3) }, [&]
        {
            expect(fileOf(clip(Guide)).getFileName() == "tone2_pitch-3.wav", fileOf(clip(Guide)).getFileName());
            const auto b = readWav(fileOf(clip(Guide)));
            int crossings = 0;
            for (int i = 48001; i < 96000; ++i) crossings += b.getSample(0, i - 1) < 0.0f && b.getSample(0, i) >= 0.0f;
            expectWithinAbsoluteError((double) crossings, 500.0 * std::pow(2.0, -3.0 / 12.0), 3.0, "three semitones below the original");
        });
        edits("back to the original", [&] { openClip(Guide); }, { key, jp(u8"0 (元の音程)") }, [&] { expect(fileOf(clip(Guide)).getFileName() == "tone2.wav"); });
        a.pressUndo();
        noChange("the original again", [&] { openClip(Guide); Menu::choose({ key, jp(u8"0 (元の音程)") }); });
        noChange("cancel", [&]
        {
            writeTone(audio("long.wav"), 240.0);
            track(Guide)->getLane(0)->clips[0]->setFile(audio("long.wav"));
            const auto was = state();
            answering({ { u8"キーを +5 へ変換中...", "Cancel" } }, [&] { openClip(Guide); Menu::choose({ key, semis(5) }); });
            expect(state() == was, "nothing changed"); expect(! audio("long_pitch+5.wav").existsAsFile(), "no unfinished file is left");
            track(Guide)->getLane(0)->clips[0]->setFile(audio("tone2.wav"));
        });

        beginTest("the original is gone");
        openClip(Guide, 1); Menu::choose({ key, semis(1) });
        audio("tone0.wav").moveFileTo(audio("elsewhere.wav"));
        noChange("cannot go back", [&] { openClip(Guide, 1); Menu::choose({ key, jp(u8"0 (元の音程)") }); });
        audio("elsewhere.wav").moveFileTo(audio("tone0.wav"));
        a.pressUndo();

        beginTest("back to the original length");
        tv.applyClipStretch(track(Guide), clip(Guide), 0.75, false);
        expectWithinAbsoluteError(clip(Guide)->getDuration(), 1.5, 0.01);
        edits("a stretched clip changes key", [&] { openClip(Guide); }, { key, semis(2) }, [&]
        {
            expectWithinAbsoluteError(clip(Guide)->getDuration(), 1.5, 0.01, "keeps its length");
            expectEquals(clip(Guide)->getStretch().semitones, 2.0);
        });
        edits("100%", [&] { openClip(Guide); }, { jp(u8"元の長さに戻す (100%)") }, [&]
        {
            expectWithinAbsoluteError(clip(Guide)->getDuration(), 2.0, 0.01); expect(fileOf(clip(Guide)).getFileName() == "tone2.wav", "the original file again");
        });
    }

    // ── 左のトラック欄 ──
    TrackHeaderView* header(int t)
    {
        const auto v = allParts<TrackHeaderView>(app->headers());
        return t < (int) v.size() ? v[(size_t) t] : nullptr;
    }
    void openTrack(int t) { if (auto* h = header(t)) rightClickAt(*h, { 20, 8 }); }
    void selectTracks(std::vector<int> v) { app->headers().setSelectedTracks(v); }

    void testTrackMenu()
    {
        App a; build(a, "TrackMenu");
        const auto loud = jp(u8"ラウドネスを ") + juce::String(a.settings().loudnessTargetLufs, 1) + jp(u8" LUFS に合わせる");
        const auto colour = jp(u8"トラックカラー"), move = jp(u8"フォルダへ移動"), leave = jp(u8"フォルダから出す"), dup = jp(u8"トラックを複製"), del = jp(u8"トラックを削除");
        const auto dupFull = platformShortcutText(dup + jp(u8" (Option: TList を除く)"));

        beginTest("track menu: the items for each kind of track");
        a.headers().onAddClickTrack(); a.undo().clearUndoHistory(); pump(30);
        const int Click = a.tracks().indexOf(a.tracks().getClickTrack());
        selectTracks({ Vocal });
        items("audio", [&] { openTrack(Vocal); }, { colour + " >", loud, move + " >", dupFull, del });
        items("folder", [&] { openTrack(Folder); }, { colour + " >", loud, del });
        items("inside a folder", [&] { openTrack(Child); }, { colour + " >", loud, move + " >", leave, dupFull, del });
        items("midi", [&] { openTrack(Midi); }, { colour + " >", move + " >", dupFull, del });
        items("click", [&] { openTrack(Click); }, { colour + " >", dupFull, del });

        beginTest("track menu: a right-click on any button or label opens it, and nothing else happens");
        for (int t = 0; t < a.tracks().getTrackCount(); ++t)
            for (int n = 0;; ++n)
            {
                juce::Array<juce::Component*> parts;
                for (auto* c : header(t)->getChildren())
                    if (c->isVisible() && c->isEnabled() && ! c->getBounds().isEmpty() && (dynamic_cast<juce::Button*>(c) != nullptr || dynamic_cast<juce::Label*>(c) != nullptr))
                        parts.add(c);
                if (n >= parts.size()) break;
                const auto was = state() + a.tracks().getTrack(t)->getName();
                const auto name = "track " + juce::String(t) + " part " + juce::String(n) + " " + parts[n]->getName();
                if (auto* b = dynamic_cast<juce::TextButton*>(parts[n]); b != nullptr && (b->getButtonText() == "Sine" || b->getButtonText() == "Saw" || b->getButtonText() == "Square")) continue;   // 右クリックは内蔵シンセの ON / OFF
                expect(realRightClick(*parts[n]).contains(colour), name + ": the track menu");
                expect(state() + a.tracks().getTrack(t)->getName() == was, name + ": nothing changes");
            }

        beginTest("track menu: colour, duplicate, delete");
        edits("colour", [&] { openTrack(Guide); }, { colour, "Purple" }, [&] { expect(track(Guide)->getColour() == juce::Colour(0xff7a5aa5)); });
        edits("duplicate", [&] { openTrack(Vocal); }, { dup }, [&]
        {
            expectEquals(a.tracks().getTrackCount(), 7);
            expect(clipCount(track(1), 0) == 1 && takeCount(track(1)) == 1, "with its takes, right below");
        });
        edits("delete", [&] { openTrack(Guide); }, { del }, [&] { expectEquals(a.tracks().getTrackCount(), 5); expect(track(1)->isFolderTrack(), "the right one"); });
        edits("delete a folder: what is inside stays", [&] { openTrack(Folder); }, { del }, [&] { expectEquals(a.tracks().getTrackCount(), 5); expect(track(2)->getFolderParent() == nullptr); });
        selectTracks({ Vocal, Guide });
        items("two selected", [&] { openTrack(Guide); }, { colour + " >", loud, move + " (2) >", dupFull, jp(u8"選択中のトラックを削除 (2)") });
        edits("delete two", [&] { selectTracks({ Vocal, Guide }); openTrack(Guide); }, { jp(u8"選択中のトラックを削除") }, [&] { expectEquals(a.tracks().getTrackCount(), 4); });
        edits("a track outside the selection", [&] { selectTracks({ Vocal, Guide }); openTrack(Midi); }, { del }, [&] { expectEquals(a.tracks().getTrackCount(), 5); expect(! a.tracks().hasMidiTrack(), "just that one"); });

        beginTest("track menu: folders");
        const auto folderName = track(Folder)->getName();
        openTrack(Child); expectEquals(Menu::text({ move }), "*" + folderName, "the folder it is in has a mark");
        selectTracks({ Child });
        edits("leave", [&] { openTrack(Child); }, { leave }, [&] { for (int i = 0; i < a.tracks().getTrackCount(); ++i) expect(track(i)->getFolderParent() == nullptr); });
        edits("move two into it", [&] { selectTracks({ Vocal, Guide }); openTrack(Vocal); }, { move, folderName }, [&]
        {
            int inside = 0;
            for (int i = 0; i < a.tracks().getTrackCount(); ++i) inside += track(i)->getFolderParent() != nullptr;
            expectEquals(inside, 3); expect(track(0)->isFolderTrack(), "right below the folder");
        });

        beginTest("track menu: loudness");
        selectTracks({ Vocal });
        const auto before = state();
        answering({ { u8"ラウドネス調整", u8"適用" } }, [&] { openTrack(Vocal); expect(Menu::choose({ loud })); });
        expectWithinAbsoluteError(lufs(clip(Vocal), track(Vocal)) + track(Vocal)->getVolume(), (double) a.settings().loudnessTargetLufs, 0.15);
        undoRedo("loudness", before);
        noChange("cancel", [&] { answering({ { u8"ラウドネス調整", u8"キャンセル" } }, [&] { openTrack(Vocal); Menu::choose({ loud }); }); });
        noChange("nothing to measure", [&] { answering({ { u8"ラウドネス測定", "OK" } }, [&] { openTrack(Child); Menu::choose({ loud }); }); });

        beginTest("the track disappears while its menu is open");
        openTrack(Guide);
        Menu::choose({ colour, "Red" }, [&] { a.tracks().extractTrack(Guide); a.headers().refresh(); });
        expectEquals(a.tracks().getTrackCount(), 5);
    }

    // ── プラグイン ──
    juce::String names(PluginChain& c)
    {
        juce::StringArray v;
        for (int i = 0; i < c.getNumPlugins(); ++i)
            v.add(c.getPlugin(i) != nullptr ? c.getPlugin(i)->getName() + (c.isBypassed(i) ? "/off" : "") : c.getMissingPlugin(i) != nullptr ? "missing" : "-");
        while (v.size() > 0 && v[v.size() - 1] == "-") v.remove(v.size() - 1);
        return v.joinIntoString(" ");
    }
    static int editorWindows()
    {
        int n = 0;
        for (int i = 0; i < juce::TopLevelWindow::getNumTopLevelWindows(); ++i)
            n += findPart<juce::AudioProcessorEditor>(*juce::TopLevelWindow::getTopLevelWindow(i)) != nullptr;
        return n;
    }
    static void closeEditors()
    {
        for (int i = juce::TopLevelWindow::getNumTopLevelWindows(); --i >= 0;)
            if (auto* w = dynamic_cast<juce::DocumentWindow*>(juce::TopLevelWindow::getTopLevelWindow(i)); w != nullptr && findPart<juce::AudioProcessorEditor>(*w) != nullptr) w->closeButtonPressed();
        pump(60);
    }

    void testPluginMenus()
    {
        App a; build(a, "PluginMenus");
        auto& master = FLOW_GET(a.mc, masterPanel);
        for (int i = 0; i < a.tracks().getTrackCount(); ++i) track(i)->setInsertSlotsVisible(true);
        a.headers().forceRebuild(); master.setInsertSlotsVisible(true); pump(60);
        const auto eq = jp(u8"EQ"), comp = jp(u8"コンプ"), reverb = jp(u8"リバーブ");
        const auto edit = jp(u8"エディタを開く"), bypass = jp(u8"バイパス"), unbypass = jp(u8"バイパスを解除"), up = jp(u8"上のスロットへ移動"), down = jp(u8"下のスロットへ移動"), del = jp(u8"削除");

        struct Side { const char* name; std::function<PluginChain&()> chain; std::function<juce::Component*()> owner; std::function<juce::TextButton*(int)> chip; int slots; };
        const std::vector<Side> sides {
            { "track", [&]() -> PluginChain& { return track(Vocal)->getPluginChain(); }, [&]() -> juce::Component* { return header(Vocal); },
              [&](int i) { return MENU_GET(*header(Vocal), InsertRack, fxChips)[i]; }, Track::insertSlotCount },
            { "master", [&]() -> PluginChain& { return a.engine().getMasterChain(); }, [&]() -> juce::Component* { return &master; },
              [&](int i) { return MENU_GET(master, InsertRack, fxChips)[i]; }, MENU_GET(master, InsertRack, fxChips).size() } };
        for (auto& s : sides)
        {
            const auto openChip = [&](int i) { pump(40); auto* chip = s.chip(i); s.owner()->mouseDown(mouseAt(*chip, { 30, 8 }, juce::ModifierKeys::rightButtonModifier, { 30, 8 })); };
            const auto add = [&](int i) { pump(100); s.chip(i)->triggerClick(); };

            beginTest(juce::String(s.name) + ": the menu for adding, every built-in effect");
            add(0); expect(Menu::text().startsWith("Utawave >"), "built-in effects first");
            for (auto* n : { u8"EQ", u8"コンプ", u8"ディエッサー", u8"ゲート", u8"マキシマイザー", u8"ディレイ", u8"リバーブ" })
                edits(n, [&] { add(0); }, { "Utawave", jp(n) }, [&] { expectEquals(names(s.chain()), jp(n)); expectEquals(editorWindows(), 1, "its window opens"); closeEditors(); });
            expectEquals(editorWindows(), 0);
            add(1); Menu::choose({ "Utawave", eq }); add(2); Menu::choose({ "Utawave", comp });
            closeEditors(); expectEquals(names(s.chain()), "- " + eq + " " + comp);

            beginTest(juce::String(s.name) + ": the menu of an effect");
            items("first in use", [&] { openChip(1); }, { edit, bypass, up, down, del });
            edits("bypass", [&] { openChip(1); }, { bypass }, [&] { expectEquals(names(s.chain()), "- " + eq + "/off " + comp); });
            openChip(1); Menu::choose({ bypass });
            items("bypassed", [&] { openChip(1); }, { edit, unbypass, up, down, del });
            edits("bypass off", [&] { openChip(1); }, { unbypass }, [&] { expectEquals(names(s.chain()), "- " + eq + " " + comp); });
            openChip(1); Menu::choose({ unbypass });
            edits("move up", [&] { openChip(1); }, { up }, [&] { expectEquals(names(s.chain()), eq + " - " + comp); });
            edits("move down: they change places", [&] { openChip(1); }, { down }, [&] { expectEquals(names(s.chain()), "- " + comp + " " + eq); });
            edits("delete", [&] { openChip(1); }, { del }, [&] { expectEquals(names(s.chain()), "- - " + comp); });
            openChip(1); Menu::choose({ up });
            items("the top slot", [&] { openChip(0); }, { edit, bypass, "(" + up + ")", down, del });
            add(s.slots - 1); Menu::choose({ "Utawave", reverb }); closeEditors();
            items("the bottom slot", [&] { openChip(s.slots - 1); }, { edit, bypass, up, "(" + down + ")", del });
            openChip(0); Menu::choose({ edit }); expectEquals(editorWindows(), 1);
            openChip(0); Menu::choose({ edit }); expectEquals(editorWindows(), 1, "not a second one");
            openChip(0); Menu::choose({ del }); expectEquals(editorWindows(), 0, "deleting closes its window");

            beginTest(juce::String(s.name) + ": an effect that could not be loaded");
            juce::XmlElement gone("Plugin"); gone.setAttribute("name", "Gone"); gone.setAttribute("id", "VST3-Gone-1-2");
            s.chain().setMissingPlugin(1, gone);
            if (s.owner() == &master) master.setPluginChain(&a.engine().getMasterChain()); else a.headers().forceRebuild();
            const auto replace = jp(u8"別のプラグインに置き換える..."), remove = jp(u8"取り除く (設定も消えます)");
            items("missing", [&] { openChip(1); }, { replace, remove });
            openChip(1); expect(Menu::chooseThen(replace, { "Utawave", eq })); closeEditors();
            expect(names(s.chain()).startsWith("- " + eq), names(s.chain()));
            a.pressUndo(); pump(40); expect(s.chain().getMissingPlugin(1) != nullptr, "undo brings it back");
            openChip(1); expect(Menu::choose({ remove })); expect(s.chain().getMissingPlugin(1) == nullptr, "removed");
            a.pressUndo(); pump(40); expect(s.chain().getMissingPlugin(1) != nullptr, "undo brings it back");
        }

        beginTest("track menu: insert FX");
        pump(40); MENU_GET(*header(Guide), InsertRack, fxChips)[0]->triggerClick(); Menu::choose({ "Utawave", comp }); closeEditors();
        const auto fx = jp(u8"インサート FX");
        openTrack(Guide); expect(Menu::choose({ fx, comp, edit })); expectEquals(editorWindows(), 1); closeEditors();
        edits("delete", [&] { openTrack(Guide); }, { fx, comp, del }, [&] { expectEquals(names(track(Guide)->getPluginChain()), juce::String()); });

        beginTest("show and hide the insert slots");
        const auto show = jp(u8"INS スロットを表示"), hide = jp(u8"INS スロットを非表示");
        const auto openHeader = [&] { rightClickAt(a.headers(), { 60, 10 }); };
        items("all shown", openHeader, { "*" + show, hide });
        openHeader(); Menu::choose({ hide }); for (int i = 0; i < a.tracks().getTrackCount(); ++i) expect(! track(i)->isInsertSlotsVisible());
        items("all hidden", openHeader, { show, "*" + hide });
        track(1)->setInsertSlotsVisible(true);
        items("some", openHeader, { show, hide });
        openHeader(); Menu::choose({ show }); for (int i = 0; i < a.tracks().getTrackCount(); ++i) expect(track(i)->isInsertSlotsVisible());
        const auto openMaster = [&] { rightClickAt(master, { 10, 10 }); };
        items("master shown", openMaster, { "*" + show, hide });
        openMaster(); Menu::choose({ hide });
        items("master hidden", openMaster, { show, "*" + hide });
        openMaster(); Menu::choose({ show });
    }

    // ── MIDI ──
    MidiClip* midi(int n) { return n < track(Midi)->getMidiClipCount() ? track(Midi)->getMidiClip(n) : nullptr; }
    juce::Point<int> onMidi(int n) { return on(midi(n)->getStartPosition(), midi(n)->getEndPosition(), Midi); }
    void openMidi(int n) { rightClickAt(app->timeline(), onMidi(n)); }
    static double noteOnTime(MidiClip* c, int nth = 0)
    {
        for (auto* e : c->getSequence()) if (e->message.isNoteOn() && nth-- == 0) return e->message.getTimeStamp();
        return -1.0;
    }

    void testMidiMenus()
    {
        App a; build(a, "MidiMenus");
        const auto open = jp(u8"ピアノロールを開く"), quantize = jp(u8"クォンタイズ (GRID)"), join = jp(u8"選択したMIDIクリップを結合"), del = jp(u8"削除");
        track(Vocal)->setLanesCollapsed(true); a.headers().refresh();
        a.toolbar().onSnapModeSelected((int) SnapMode::Off);

        beginTest("midi clip menu");
        items("grid off", [&] { openMidi(0); }, { open, "(" + quantize + ")", del });
        a.toolbar().onSnapModeSelected((int) SnapMode::Quarter);
        items("grid on", [&] { openMidi(0); }, { open, quantize, del });
        edits("quantize", [&] { openMidi(0); }, { quantize }, [&] { expectWithinAbsoluteError(noteOnTime(midi(0)), 0.5, 1.0e-6); expectWithinAbsoluteError(noteOnTime(midi(1)), 0.57, 1.0e-6, "only this clip"); });
        edits("delete", [&] { openMidi(0); }, { del }, [&] { expectEquals(track(Midi)->getMidiClipCount(), 1); expect(midi(0)->getStartPosition() == 4.0); });
        const auto both = [&] { clickAt(a.timeline(), onMidi(0)); clickAt(a.timeline(), onMidi(1), kShiftKey); openMidi(1); };
        items("two selected", both, { open, quantize, join + " (2)", del + " (2)" });
        edits("join", both, { join }, [&]
        {
            expectEquals(track(Midi)->getMidiClipCount(), 1);
            expectWithinAbsoluteError(midi(0)->getEndPosition(), 6.0, 1.0e-6);
            expectWithinAbsoluteError(noteOnTime(midi(0), 1), 4.57, 1.0e-6, "the notes stay where they were");
        });
        edits("delete two", both, { del }, [&] { expectEquals(track(Midi)->getMidiClipCount(), 0); });

        beginTest("piano roll: the menu of the notes");
        a.timeline().clearSelectionsAfterExternalEdit();
        openMidi(0); expect(Menu::choose({ open }));
        auto* roll = findInWindows<PianoRollEditor>();
        expect(roll != nullptr, "the piano roll opens"); if (roll == nullptr) return;
        roll->keyPressed(juce::KeyPress('A', kCmdKey, 0));
        const auto openNotes = [&] { rightClickAt(*roll, noteAt(*roll)); };
        const auto q = jp(u8"クォンタイズ (開始位置)  (Q)"), ends = jp(u8"終端をグリッドへ"), same = jp(u8"長さを揃える"), overlap = jp(u8"重なりを解消"), legato = jp(u8"レガート  (L)"),
                   copy = jp(u8"複製") + platformShortcutText("  (Cmd+D)"), remove = jp(u8"削除  (Delete)");
        roll->setSnapMode(SnapMode::Off);
        items("grid off, one note", openNotes, { "(" + q + ")", "(" + ends + ")", "(" + same + ")", overlap, legato, copy, remove });
        roll->setSnapMode(SnapMode::Quarter);
        items("grid on", openNotes, { q, ends, "(" + same + ")", overlap, legato, copy, remove });
        const auto noteEnd = [&] { for (auto* e : midi(0)->getSequence()) if (e->message.isNoteOff()) return e->message.getTimeStamp(); return -1.0; };
        const auto noteCount = [&] { int n = 0; for (auto* e : midi(0)->getSequence()) n += e->message.isNoteOn(); return n; };
        edits("start to the grid", openNotes, { q }, [&] { expectWithinAbsoluteError(noteOnTime(midi(0)), 0.5, 1.0e-3); expectWithinAbsoluteError(noteEnd(), 0.9, 1.0e-3); });
        edits("end to the grid", openNotes, { ends }, [&] { expectWithinAbsoluteError(noteOnTime(midi(0)), 0.57, 1.0e-3); expectWithinAbsoluteError(noteEnd(), 1.0, 1.0e-3); });
        edits("copy", openNotes, { copy }, [&] { expectEquals(noteCount(), 2); });
        edits("remove", openNotes, { remove }, [&] { expectEquals(noteCount(), 0); });
        // 2 つ以上の音に効く項目: 同じ高さで重なる音と、離れた短い音を足す
        for (auto& n : { std::tuple<int, double, double> { 60, 0.8, 1.2 }, { 64, 1.6, 1.7 } })
        {
            midi(0)->getSequence().addEvent(juce::MidiMessage::noteOn (1, std::get<0>(n), (juce::uint8) 90), std::get<1>(n));
            midi(0)->getSequence().addEvent(juce::MidiMessage::noteOff(1, std::get<0>(n)), std::get<2>(n));
        }
        midi(0)->getSequence().updateMatchedPairs();
        roll->reloadNotesFromClip();
        roll->keyPressed(juce::KeyPress('A', kCmdKey, 0));
        a.undo().clearUndoHistory();
        const auto noteLength = [&](int nth)
        {
            for (auto* e : midi(0)->getSequence())
                if (e->message.isNoteOn() && nth-- == 0) return e->noteOffObject->message.getTimeStamp() - e->message.getTimeStamp();
            return -1.0;
        };
        const auto openAll = [&] { roll->keyPressed(juce::KeyPress('A', kCmdKey, 0)); openNotes(); };
        items("several notes", openAll, { q, ends, same, overlap, legato, copy, remove });
        edits("same length", openAll, { same }, [&] { expectWithinAbsoluteError(noteLength(2), noteLength(0), 1.0e-3); });
        edits("legato", openAll, { legato }, [&] { expectWithinAbsoluteError(noteOnTime(midi(0), 1) + noteLength(1), 1.6, 1.0e-3); expectWithinAbsoluteError(noteLength(2), 0.1, 1.0e-3); });

        beginTest("piano roll: the menu of the lane below");
        auto* lane = [&]() -> juce::Button* { for (auto* b : allParts<juce::TextButton>(*roll)) if (b->getButtonText().contains(jp(u8"▾"))) return b; return nullptr; }();
        expect(lane != nullptr); if (lane == nullptr) return;
        lane->triggerClick(); auto list = juce::StringArray::fromLines(Menu::text());
        expectEquals(list.size(), 6); expect(list[0].startsWith("*"), "velocity first");
        for (int i = 1; i < 6; ++i)
        {
            lane->triggerClick(); expect(Menu::choose({ list[i] }), list[i]);
            lane->triggerClick(); const auto now = juce::StringArray::fromLines(Menu::text());
            expect(now[i] == "*" + list[i] && ! now[0].startsWith("*"), "the mark follows: " + now.joinIntoString(" "));
        }
    }
    juce::Point<int> noteAt(PianoRollEditor& roll)   // 最初の音の真ん中
    {
        return { MENU_GET(roll, PianoRollEditor, timeToX)(noteOnTime(midi(0)) + 0.2), MENU_GET(roll, PianoRollEditor, pitchToY)(60) + 3 };
    }

    // ── ルーラー ──
    void testRulerMenus()
    {
        App a; build(a, "RulerMenus");
        auto& tv = a.timeline(); auto& ruler = tv.getRuler(); auto& s = a.settings();
        const double pps = tv.getHorizontalZoom() * 2.0;
        const auto open = [&](double sec, int y) { rightClickAt(ruler, { (int) (sec * pps - tv.getScrollX()) + 4, y }); };
        const auto add = jp(u8"ここにマーカーを追加"), clearLoop = jp(u8"ループ範囲をクリア"), clearAll = jp(u8"全マーカーをクリア"),
                   barsOn = jp(u8"小節を表示"), barsOff = jp(u8"小節を非表示"), timeOn = jp(u8"時刻を表示"), timeOff = jp(u8"時刻を非表示");

        beginTest("ruler menu");
        items("everything shown", [&] { open(6.0, 50); }, { add, clearLoop, clearAll, "*" + barsOn, barsOff, "*" + timeOn, timeOff });
        const int full = ruler.getDesiredHeight();
        open(6.0, 50); Menu::choose({ timeOff }); expect(! ruler.isTimeRowVisible() && ! s.rulerTimeRowVisible && ruler.getDesiredHeight() < full, "time");
        open(6.0, 8);  Menu::choose({ barsOff }); expect(! ruler.isBarsRowVisible() && ! s.rulerBarsRowVisible, "bars");
        items("both hidden", [&] { open(6.0, 8); }, { add, clearLoop, clearAll, barsOn, "*" + barsOff, timeOn, "*" + timeOff });
        open(6.0, 8); Menu::choose({ timeOn }); open(6.0, 8); Menu::choose({ barsOn }); expectEquals(ruler.getDesiredHeight(), full);

        beginTest("ruler menu: markers");
        open(4.0, 50); expect(Menu::choose({ add })); tv.commitMarkerNameEdit(); pump(30);
        expectEquals((int) tv.getMarkers().size(), 1);
        a.pressUndo(); expectEquals((int) tv.getMarkers().size(), 0);
        tv.addMarkersNoEdit({ { 2.0, "A" }, { 5.0, "B" } }); a.undo().clearUndoHistory();
        const auto colour = jp(u8"色"), rename = jp(u8"名前を変更"), useColour = jp(u8"マーカーに色を表示"), del = jp(u8"このマーカーを削除");
        const bool coloured = [&] { open(2.0, 8); return Menu::text().contains("*" + useColour); }();
        items("a marker", [&] { open(2.0, 8); }, { colour + " >", rename, (coloured ? "*" : "") + useColour, del });
        open(2.0, 8); Menu::choose({ useColour }); open(2.0, 8); expect(Menu::text().contains("*" + useColour) != coloured, "the mark changes"); open(2.0, 8); Menu::choose({ useColour });
        for (auto& c : { std::pair<const char*, juce::uint32> { "Orange", 0xffffaa44 }, { "Red", 0xffff5555 }, { "Green", 0xff55cc55 }, { "Blue", 0xff5599ff },
                         { "Yellow", 0xffffdd44 }, { "Purple", 0xffaa66cc }, { "Pink", 0xffff66aa }, { "Cyan", 0xff44cccc } })
        {
            open(5.0, 8); expect(Menu::choose({ colour, c.first }), c.first);
            expect(tv.getMarkers()[1].colour == juce::Colour(c.second) && tv.getMarkers()[0].colour == juce::Colour(0xffffaa44), "only this marker");
        }
        a.undo().clearUndoHistory();
        edits("colour", [&] { open(5.0, 8); }, { colour, "Red" }, {});
        edits("delete", [&] { open(2.0, 8); }, { del }, [&] { expect(tv.getMarkers().size() == 1 && tv.getMarkers()[0].name == "B"); });
        edits("clear all", [&] { open(7.0, 8); }, { clearAll }, [&] { expect(tv.getMarkers().empty()); });
        const auto before = state();
        open(5.0, 8); expect(Menu::choose({ rename }));
        auto* box = findPart<juce::TextEditor>(tv); expect(box != nullptr, "the name can be typed");
        if (box != nullptr) box->setText("Chorus", true);
        tv.commitMarkerNameEdit(); expectEquals(tv.getMarkers()[1].name, juce::String("Chorus")); undoRedo("rename", before);

        beginTest("ruler menu: tempo, meter, loop");
        s.bpmChanges = { { 3.0, 140.0 }, { 6.0, 90.0 } }; s.meterChanges = { { 2, 3, 4 } };
        tv.setAppSettings(s); a.engine().setAppSettings(s); a.undo().clearUndoHistory();
        items("a tempo", [&] { open(3.0, 22); }, { jp(u8"このテンポ変更を削除") });
        edits("delete a tempo", [&] { open(3.0, 22); }, { jp(u8"このテンポ変更を削除") }, [&] { expect(s.bpmChanges.size() == 1 && s.bpmChanges[0].bpm == 90.0); });
        const double bar3 = ruler.barStartSecs(3);
        edits("delete a meter", [&] { open(bar3, 36); }, { jp(u8"この拍子変更を削除") }, [&] { expect(s.meterChanges.empty()); });
        ruler.onSetLoopRange(1.0, 3.0); expect(FLOW_GET(a.mc, loopEndSecs) > FLOW_GET(a.mc, loopStartSecs), "a range");
        open(7.0, 50); Menu::choose({ clearLoop }); expect(FLOW_GET(a.mc, loopEndSecs) <= FLOW_GET(a.mc, loopStartSecs), "no range");
        expect(! FLOW_GET(a.mc, loopActive), "and no loop");

        beginTest("ruler menu: while recording the tempo stays");
        a.arm(track(Vocal)); a.pressRecord(); expect(waitFor([&] { return a.recording(); }));
        items("tempo", [&] { open(3.0, 22); }, { "(" + jp(u8"このテンポ変更を削除") + ")" });
        items("meter", [&] { open(bar3, 36); }, { "(" + jp(u8"この拍子変更を削除") + ")" });
        a.pressStop(); expect(waitFor([&] { return ! a.recording(); }));
    }

    // ── ボタンから出るメニュー ──
    void testSettingsMenus()
    {
        App a; build(a, "ButtonMenus");
        auto& bar = a.toolbar(); auto& s = a.settings();
        auto& grid = MENU_GET(bar, TransportBar, snapBtn); auto& countIn = MENU_GET(bar, TransportBar, countInBtn); auto& preRoll = MENU_GET(bar, TransportBar, preRollBtn);

        beginTest("grid menu: the text, the setting and the length agree");
        struct G { const char* item; double beats; };
        for (auto& g : { G { u8"1/1 ", 4.0 }, { u8"1/2 ", 2.0 }, { u8"1/4  ", 1.0 }, { u8"1/8  ", 0.5 }, { u8"1/16  ", 0.25 }, { u8"1/32 ", 0.125 }, { u8"1/4 T", 2.0 / 3.0 }, { u8"1/8 T", 1.0 / 3.0 }, { u8"1/16 T", 1.0 / 6.0 }, { "Off", 0.0 } })
        {
            grid.triggerClick(); expect(Menu::choose({ jp(g.item) }), g.item);
            expectWithinAbsoluteError(snapModeUnitSecs(s.snapMode, 120.0), g.beats * 0.5, 1.0e-9, g.item);
            expect(grid.getButtonText().removeCharacters(" ").contains(jp(g.item).removeCharacters(" ")), grid.getButtonText());
        }

        beginTest("count-in and pre-roll: only one of them");
        const auto pick = [&](juce::TextButton& b, const char* t) { b.triggerClick(); expect(Menu::choose({ jp(t) }), jp(t)); };
        for (auto& c : { std::pair<const char*, int> { u8"1 小節", 1 }, { u8"2 小節", 2 }, { u8"4 小節", 4 }, { u8"なし", 0 } }) { pick(countIn, c.first); expectEquals(s.countInBars, c.second); }
        for (auto& c : { std::pair<const char*, double> { u8"1 秒", 1.0 }, { u8"2 秒", 2.0 }, { u8"3 秒", 3.0 }, { u8"なし", 0.0 } }) { pick(preRoll, c.first); expectEquals(s.preRollSecs, c.second); }
        pick(countIn, u8"2 小節"); pick(preRoll, u8"1 秒"); expect(s.countInBars == 0 && s.preRollSecs == 1.0 && countIn.getButtonText().contains("Off"), "pre-roll turns the count-in off");
        pick(countIn, u8"4 小節"); expect(s.countInBars == 4 && s.preRollSecs == 0.0 && preRoll.getButtonText().contains("Off"), "and the other way round");

        beginTest("the menu for adding a track");
        auto* plus = [&]() -> juce::Button* { for (auto* b : allParts<juce::Button>(a.headers())) if (b->getButtonText().containsIgnoreCase("Add Track")) return b; return nullptr; }();
        expect(plus != nullptr); if (plus == nullptr) return;
        const auto mono = jp(u8"モノラルトラックを追加"), stereo = jp(u8"ステレオトラックを追加"), midiT = jp(u8"MIDI トラックを追加"), folder = jp(u8"フォルダトラックを追加"), click = jp(u8"クリックトラックを追加");
        const auto open = [&] { plus->triggerClick(); };
        a.prefs().enableFolderTracks = false; items("folders off", open, { mono, stereo, midiT, click });
        a.prefs().enableFolderTracks = true;  items("folders on", open, { mono, stereo, midiT, folder, click });
        const int n = a.tracks().getTrackCount();
        const auto added = [&](std::function<bool(Track&)> is) { bool ok = a.tracks().getTrackCount() == n + 1; int hits = 0; for (int i = 0; i < a.tracks().getTrackCount(); ++i) hits += is(*track(i)); expect(ok && hits > 0); return hits; };
        edits("mono", open, { mono }, [&] { added([](Track& t) { return ! t.isStereo(); }); });
        edits("stereo", open, { stereo }, [&] { added([](Track& t) { return t.isStereo() && ! t.isMidiTrack() && ! t.isFolderTrack(); }); });
        edits("midi", open, { midiT }, [&] { expectEquals(added([](Track& t) { return t.isMidiTrack(); }), 2); });
        edits("folder", open, { folder }, [&] { expectEquals(added([](Track& t) { return t.isFolderTrack(); }), 2); });
        edits("click", open, { click }, [&] { expectEquals(added([](Track& t) { return t.isClickTrack(); }), 1); items("only one click track", open, { mono, stereo, midiT, folder, "(" + click + ")" }); });
    }

    // ── 画面の上のメニュー ──
    void testMenuBar()
    {
        App a; build(a, "MenuBar");
        const auto text = [&](int index)
        {
            juce::StringArray v;
            auto m = FLOW_GET(a.mc, getMenuForIndex)(index, {});
            for (juce::PopupMenu::MenuItemIterator it(m); it.next();)
                if (! it.getItem().isSeparator) v.add(it.getItem().isEnabled ? it.getItem().text : "(" + it.getItem().text + ")");
            return v.joinIntoString("\n");
        };
        const auto midiOut = jp(u8"MIDI を書き出す..."), cleanUp = jp(u8"使われていない音声ファイルを整理..."), folder = jp(u8"プロジェクトフォルダを開く");

        beginTest("menu bar: what is there and what can be chosen");
        a.prefs().showMidiExportMenu = false; expect(! text(0).contains(midiOut));
        a.prefs().showMidiExportMenu = true;  expect(text(0).contains(midiOut) && ! text(0).contains("(" + midiOut));
        const auto kept = a.tracks().extractTrack(Midi); expect(text(0).contains("(" + midiOut + ")"), "no midi track"); a.headers().refresh();
        expect(text(0).contains(folder) && ! text(0).contains("(" + folder));
        a.arm(track(Vocal)); a.pressRecord(); expect(waitFor([&] { return a.recording(); }));
        expect(text(0).contains("(" + cleanUp + ")"), "not while recording");
        a.pressStop(); expect(waitFor([&] { return ! a.recording(); })); expect(! text(0).contains("(" + cleanUp));
        expectEquals(juce::StringArray::fromLines(text(1)).size(), 4, "help");

        beginTest("menu bar: the windows");
        const auto choose = [&](int id) { FLOW_GET(a.mc, menuItemSelected)(id, 0); settle(); };
        struct W { int id; const char* title; };
        for (auto& w : { W { 7, u8"プラグイン管理" }, { 6, u8"書き出し" }, { 101, u8"ショートカット一覧" } })
        {
            choose(w.id);
            auto* d = dynamic_cast<juce::DialogWindow*>(findWindow(jp(w.title)));
            expect(d != nullptr, "opens " + juce::String(w.id)); if (d == nullptr) continue;
            if (d->isCurrentlyModal(false)) d->exitModalState(0); else d->closeButtonPressed();
            expect(waitFor([&] { return findWindow(jp(w.title)) == nullptr; }), "closes " + juce::String(w.id));
        }
        choose(200); expect(findWindow(jp(u8"歌詞パッド")) != nullptr, "lyrics"); choose(200); expect(findWindow(jp(u8"歌詞パッド")) != nullptr, "comes to the front, does not close");
        a.headers().onTrackChanged(); choose(3); expect(! a.dirty(), "saves");
        int closed = 0; a.mc.onCloseProject = [&] { ++closed; };
        choose(5); expectEquals(closed, 1, "nothing to save: closes at once");
        a.headers().onTrackChanged();
        answering({ { u8"変更を保存しますか?", u8"キャンセル" } }, [&] { choose(5); }); expectEquals(closed, 1, "cancelled");
        answering({ { u8"変更を保存しますか?", u8"保存しない" } }, [&] { choose(5); }); expectEquals(closed, 2);
    }

    // メニューを開いたままアプリを閉じても、消えた画面を触らない (メモリ検査版で見つかる)
    void testClosingWithAnOpenMenu()
    {
        beginTest("closing the song while a menu is open");
        const std::vector<std::function<void(App&)>> open {
            [&](App&) { openClip(Vocal); }, [&](App&) { openTrack(Vocal); }, [&](App&) { openMidi(0); },
            [&](App& a) { rightClickAt(a.timeline().getRuler(), { 300, 50 }); },
            [&](App& a) { a.timeline().addMarkersNoEdit({ { 0.0, "A" } }); rightClickAt(a.timeline().getRuler(), { 4, 8 }); },
            [&](App& a) { MENU_GET(a.toolbar(), TransportBar, snapBtn).triggerClick(); },
            [&](App& a) { MENU_GET(a.toolbar(), TransportBar, countInBtn).triggerClick(); },
            [&](App& a) { rightClickAt(FLOW_GET(a.mc, masterPanel), { 10, 10 }); },
            [&](App& a) { rightClickAt(a.headers(), { 60, 10 }); },
            [&](App& a) { track(Vocal)->setInsertSlotsVisible(true); a.headers().forceRebuild(); MENU_GET(*header(Vocal), InsertRack, fxChips)[0]->triggerClick(); } };
        int n = 0;
        for (auto& f : open)
        {
            {
                App a; build(a, "Closing" + juce::String(++n));
                f(a);
                expect(Menu::whenOpen([] {}), "opened " + juce::String(n));
            }
            // 残ったメニューを選んでも (選ばずに閉じても) 何も起きない
            for (auto& i : Menu::items()) if (i.enabled && ! i.submenu) { i.handler->getActions().invoke(juce::AccessibilityActionType::press); break; }
            pump(60); Menu::close();
        }
    }
};
static const auto contextMenuTests = ContextMenuTests::all();
