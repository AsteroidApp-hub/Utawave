// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// ショートカットキーのテスト。本物の画面にキーを 1 つずつ渡し、
//   ・一覧 (Cmd+/) に載っているキーが、書いてあるとおりに働く (一覧に足してテストを書かないと失敗する)
//   ・何も無い曲・いろいろな種類のトラック・録音中・ドラッグ中・処理中に全部のキーを押しても壊れない
// を確かめる。マウスを使う項目 (クリック / ドラッグ / スクロール) は一覧の照合から除く。

#include "FlowCommon.h"
#include "../../Source/UI/ModalTaskGuard.h"

namespace peek
{
    FLOW_EXPOSE(shortcutsWindow,    std::unique_ptr<juce::DialogWindow> MainComponent::*)
    FLOW_EXPOSE(handleGlobalKey,    bool (MainComponent::*)(int, int))
    FLOW_EXPOSE(selectedTrackIndex, int MainComponent::*)
}

namespace
{

constexpr int kCmd = juce::ModifierKeys::commandModifier, kShift = juce::ModifierKeys::shiftModifier, kAlt = juce::ModifierKeys::altModifier;

struct Key { const char* name; int code; int mods; juce::juce_wchar text; };   // name = 一覧に載せている書き方

// 一覧のキーを 1 つずつにばらしたもの。押す順は「全部押す」テストで使う
const std::vector<Key>& allKeys()
{
    using K = juce::KeyPress;
    static const std::vector<Key> keys {
        { u8"Space", K::spaceKey, 0, ' ' }, { u8"S", 's', 0, 's' }, { u8"R", 'r', 0, 'r' }, { u8"Q", 'q', 0, 'q' },
        { u8"L", 'l', 0, 'l' }, { u8"Option+C", 'c', kAlt, 0 }, { u8"P", 'p', 0, 'p' },
        { u8"[ / ]", '[', 0, '[' }, { u8"[ / ]", ']', 0, ']' }, { u8"Shift+Enter", K::returnKey, kShift, 0 },
        { u8"Home / 0 / Return", K::homeKey, 0, 0 }, { u8"Home / 0 / Return", '0', 0, '0' }, { u8"Home / 0 / Return", K::returnKey, 0, 0 },
        { u8"Cmd+O", 'o', kCmd, 0 }, { u8"Cmd+S", 's', kCmd, 0 }, { u8"Cmd+Shift+S", 's', kCmd | kShift, 0 },
        { u8"Cmd+I", 'i', kCmd, 0 }, { u8"Cmd+E", 'e', kCmd, 0 }, { u8"Cmd+,", ',', kCmd, 0 },
        { u8"Cmd+Z / Cmd+Shift+Z (Cmd+Y)", 'z', kCmd, 0 }, { u8"Cmd+Z / Cmd+Shift+Z (Cmd+Y)", 'z', kCmd | kShift, 0 },
        { u8"Cmd+Z / Cmd+Shift+Z (Cmd+Y)", 'y', kCmd, 0 }, { u8"Cmd+A", 'a', kCmd, 0 },
        { u8"Cmd+C / Cmd+X / Cmd+V", 'c', kCmd, 0 }, { u8"Cmd+C / Cmd+X / Cmd+V", 'x', kCmd, 0 }, { u8"Cmd+C / Cmd+X / Cmd+V", 'v', kCmd, 0 },
        { u8"Cmd+D", 'd', kCmd, 0 }, { u8"Delete / Backspace", K::deleteKey, 0, 0 }, { u8"Delete / Backspace", K::backspaceKey, 0, 0 },
        { u8"← / →", K::leftKey, 0, 0 }, { u8"← / →", K::rightKey, 0, 0 },
        { u8"Shift+← / →", K::leftKey, kShift, 0 }, { u8"Shift+← / →", K::rightKey, kShift, 0 },
        { u8"F", 'f', 0, 'f' }, { u8"X", 'x', 0, 'x' },
        { u8"Shift+R", 'r', kShift, 'R' }, { u8"Shift+S", 's', kShift, 'S' }, { u8"Shift+M", 'm', kShift, 'M' },
        { u8"Shift+I", 'i', kShift, 'I' }, { u8"Shift+T", 't', kShift, 'T' },
        { u8"↑ / ↓", K::upKey, 0, 0 }, { u8"↑ / ↓", K::downKey, 0, 0 },
        { u8"Option+↑ / ↓", K::upKey, kAlt, 0 }, { u8"Option+↑ / ↓", K::downKey, kAlt, 0 }, { u8"Shift+↑", K::upKey, kShift, 0 },
        { u8"N / B", 'n', 0, 'n' }, { u8"N / B", 'b', 0, 'b' }, { u8"+ / −", ';', 0, ';' }, { u8"+ / −", '-', 0, '-' },
        { u8"Shift+N / Shift+B", 'n', kShift, 'N' }, { u8"Shift+N / Shift+B", 'b', kShift, 'B' },
        { u8"Shift+0", '0', kShift, 0 }, { u8"Shift+1", '1', kShift, '!' }, { u8"Shift+2", '2', kShift, '"' }, { u8"Shift+3", '3', kShift, '#' },
        { u8"Shift+4", '4', kShift, '$' }, { u8"Shift+5", '5', kShift, '%' }, { u8"Shift+6", '6', kShift, '&' }, { u8"Shift+7", '7', kShift, '\'' },
        { u8"Shift+8", '8', kShift, '(' }, { u8"Shift+9", '9', kShift, ')' },
        { u8"Shift+F", 'f', kShift, 'F' }, { u8"Cmd+/", '/', kCmd, 0 },
    };
    return keys;
}

// ファイルを選ぶ OS の画面を出すキー (テストでは画面が出る前に取りやめる)
bool opensFilePicker(const Key& k) { return (k.mods & kCmd) != 0 && (k.code == 'o' || k.code == 'i' || (k.code == 's' && (k.mods & kShift) != 0)); }

} // namespace

class ShortcutTests : public FlowTest
{
public:
    ShortcutTests() : FlowTest("keyboard shortcuts") {}

    void runTest() override
    {
        testListIsCovered();
        testTransport();
        testNavigation();
        testGridAndView();
        testTracks();
        testEditing();
        testTakes();
        testFilesAndWindows();
        testEveryKeyEverywhere();
    }

private:
    juce::File file;
    App* app {};

    // ボーカル (本線 1〜4 秒 + テイク 2 本) / ガイド (0〜2 秒と 2〜4 秒が接する) / 閉じたフォルダとその中 / MIDI。120BPM = 1 小節 2 秒
    enum { Vocal, Guide, Folder, Child, Midi };
    void build(App& a, const juce::String& name)
    {
        app = &a;
        file = projectPath(name);
        create(a, file);
        const auto audio = file.getParentDirectory().getChildFile("Audio");
        for (int i = 0; i < 4; ++i) writeTone(audio.getChildFile("tone" + juce::String(i) + ".wav"), 6.0, 300.0 + 100.0 * i);
        auto tone = [&](int i) { return audio.getChildFile("tone" + juce::String(i) + ".wav"); };
        auto* vocal = a.addTrack();
        auto put = [](AudioClip* c, double offset = 0.0) { c->setFileOffset(offset); };
        put(vocal->addClipToLane0(tone(0), 1.0, 3.0));
        put(vocal->ensureLane(1)->addClip(tone(1), 1.0, 3.0, vocal->getFormatManager(), vocal->getThumbnailCache()));
        put(vocal->ensureLane(2)->addClip(tone(2), 1.0, 3.0, vocal->getFormatManager(), vocal->getThumbnailCache()));
        auto* guide = a.addTrack();
        put(guide->addClipToLane0(tone(3), 0.0, 2.0));
        put(guide->addClipToLane0(tone(0), 2.0, 2.0), 1.0);
        a.headers().onAddFolderTrack();
        a.addTrack();
        a.headers().onAddMidiTrack();
        a.trackEditor().moveToFolder({ Child }, Folder);
        track(Midi)->addMidiClip(0.0, 2.0);
        track(Folder)->setFolderOpen(false);
        a.headers().refresh();
        a.timeline().addMarkersNoEdit({ { 2.5, "A" }, { 5.0, "B" } });
        expectEquals(a.tracks().getTrackCount(), 5);
        expect(track(Folder)->isFolderTrack() && track(Child)->getFolderParent() == track(Folder) && track(Midi)->isMidiTrack(), "the scene");
        a.undo().clearUndoHistory();
        a.saveTo(file);
        select(Vocal);
        pump(40);
    }
    Track* track(int i) { return app->tracks().getTrack(i); }
    void select(int i) { app->headers().setSelectedTrack(i); FLOW_GET(app->mc, selectedTrackIndex) = i; }
    int  selected() { return FLOW_GET(app->mc, selectedTrackIndex); }
    juce::String state() { app->saveTo(file); return songState(file); }

    bool press(int code, int mods = 0, juce::juce_wchar text = 0) { return app->mc.keyPressed(juce::KeyPress(code, mods, text), nullptr); }
    void near(double got, double want, const char* what, double tolerance = 1.0e-6) { expectWithinAbsoluteError(got, want, tolerance, what); }

    // 編集のキー: 中身が変わり、1 回の「元に戻す」で元どおりになる
    void edits(const char* what, std::function<void()> key, std::function<void()> check = {})
    {
        const auto before = state();
        key();
        const auto after = state();
        expect(before != after, juce::String(what) + ": nothing changed");
        if (check) check();
        press('z', kCmd);
        expect(state() == before, juce::String(what) + ": undo " + firstDifference(before, state()));
        press('z', kCmd | kShift);
        expect(state() == after, juce::String(what) + ": redo");
        press('z', kCmd);
    }

    // 一覧に載っているキーの項目を、ソースから集める
    void testListIsCovered()
    {
        beginTest("every key in the shortcut list has a test, and the list has no unknown keys");
        const auto source = juce::File(juce::String::fromUTF8(UTAWAVE_TESTS_DIR)).getSiblingFile("Source/UI/ShortcutsWindow.cpp").loadFileAsString();
        const auto list = source.fromFirstOccurrenceOf("std::vector<Section> list {", false, false).upToFirstOccurrenceOf("\n    };", false, false);
        juce::StringArray listed, tested;
        for (auto line : juce::StringArray::fromLines(list))
        {
            line = line.trim();
            if (! line.startsWith("{ u8\"") || ! line.endsWith("},") || ! line.contains("\",")) continue;
            const auto key = line.fromFirstOccurrenceOf("u8\"", false, false).upToFirstOccurrenceOf("\"", false, false);
            bool mouse = false;
            for (auto* m : { u8"クリック", u8"ドラッグ", u8"スクロール", u8"ホールド" }) mouse = mouse || key.contains(juce::String::fromUTF8(m));
            if (! mouse && line.fromFirstOccurrenceOf("\",", false, false).contains("u8\"")) listed.addIfNotAlreadyThere(key);
        }
        for (auto& k : allKeys()) tested.addIfNotAlreadyThere(juce::String::fromUTF8(k.name));
        expectGreaterThan(listed.size(), 40, "found the list");
        for (auto& k : listed) expect(tested.contains(k), "no test for: " + k);
        for (auto& k : tested) expect(listed.contains(k), "not in the list: " + k);
    }

    void testTransport()
    {
        App a; build(a, "Transport");
        beginTest("space, S, home / 0 / return");
        a.seek(1.0);
        press(juce::KeyPress::spaceKey, 0, ' ');
        expect(a.playing()); a.waitForPosition(1.2);
        press(juce::KeyPress::spaceKey, 0, ' ');
        expect(! a.playing());
        near(a.pos(), 1.0, "back to where it started", 0.02);
        press(juce::KeyPress::spaceKey, 0, ' '); a.waitForPosition(1.2);
        press('s', 0, 's');
        expect(! a.playing());
        for (auto [code, playing] : std::vector<std::pair<int, bool>> { { juce::KeyPress::homeKey, false }, { '0', true }, { juce::KeyPress::returnKey, true }, { juce::KeyPress::numberPad0, false } })
        {
            a.seek(3.0);
            if (playing) { a.pressPlay(); a.waitForPosition(3.1); }
            expect(press(code));
            expect(! a.playing()); near(a.pos(), 0.0, "at the start");
        }
        press(juce::KeyPress::spaceKey, 0, ' '); a.waitForPosition(0.2); press('s', 0, 's');
        near(a.pos(), 0.0, "stopping does not jump to the old position", 0.02);

        beginTest("P, L: the selection becomes the loop range, loop on / off");
        press('l', 0, 'l');
        expect(! a.loop().active, "no range, no loop");
        a.timeline().setSelectionRange(1.5, 3.5, true);
        press('p', 0, 'p');
        near(a.loop().start, 1.5, "loop start"); near(a.loop().end, 3.5, "loop end");
        press('l', 0, 'l'); expect(a.loop().active);
        press('l', 0, 'l'); expect(! a.loop().active);

        beginTest("option+C: the click");
        const bool was = a.toolbar().isMetronomeActive();
        press('c', kAlt); expect(a.toolbar().isMetronomeActive() != was);
        press('c', kAlt); expect(a.toolbar().isMetronomeActive() == was);
        a.headers().onAddClickTrack();
        auto* click = a.tracks().getClickTrack();
        expect(click != nullptr);
        if (click != nullptr)
        {
            const bool muted = click->isMuted();
            press('c', kAlt); expect(click->isMuted() != muted, "the click track follows");
            press('c', kAlt); expect(click->isMuted() == muted);
        }

        beginTest("R and Q");
        a.arm(track(Child)); a.seek(2.0);
        press('q', 0, 'q'); expect(! a.recording(), "Q while stopped does nothing");
        press('r', 0, 'r'); expect(a.recording()); a.waitForPosition(2.3);
        press('q', 0, 'q'); expect(waitFor([&] { return a.recording(); }), "Q starts again"); a.waitForPosition(2.3);
        press('r', 0, 'r'); expect(! a.recording());
        expectEquals(clipCount(track(Child), 0), 1, "one take");
        near(mainClip(track(Child)) != nullptr ? mainClip(track(Child))->getStartPosition() : -1.0, 2.0, "recorded from where R was pressed", 1.0e-4);

        beginTest("keys taken before the window gets them (Mac): the same results, a moment later");
        const auto global = [&](int key, int mods = 0) { return (a.mc.*access(peek::handleGlobalKeyTag{}))(key, mods); };
        a.pressStop(); settle(); a.seek(1.0);
        expect(global(' ')); expect(! a.playing(), "not at once"); expect(waitFor([&] { return a.playing(); }));
        expect(global('S')); expect(waitFor([&] { return ! a.playing(); }));
        expect(! global('q') && ! global('s', kCmd) && ! global('r', kShift) && ! global('x'), "left to the window");
        expect(global('r')); expect(waitFor([&] { return a.recording(); })); a.waitForPosition(1.3);
        expect(global('q')); settle(); expect(waitFor([&] { return a.recording(); })); a.waitForPosition(1.3);
        expect(global(' ')); expect(waitFor([&] { return ! a.recording() && ! a.playing(); }));

        beginTest("the loop range stays as it was while recording");
        a.timeline().setSelectionRange(0.5, 1.0, true);
        a.seek(4.0);
        press('r', 0, 'r'); expect(a.recording()); a.waitForPosition(4.2);
        press('p', 0, 'p'); press('l', 0, 'l');
        near(a.loop().start, 1.5, "loop start"); near(a.loop().end, 3.5, "loop end");
        expect(! a.loop().active);
        press('r', 0, 'r'); expect(! a.recording());
    }

    void testNavigation()
    {
        App a; build(a, "Navigation");
        beginTest("N / B: by bar, also from the middle of a bar and across a meter change");
        auto go = [&](int code, double want, int mods = 0) { press(code, mods, (juce::juce_wchar) code); near(a.pos(), want, "position", 1.0e-4); };
        a.seek(0.0); go('n', 2.0); go('n', 4.0); go('b', 2.0); go('b', 0.0); go('b', 0.0);
        a.seek(3.3); go('b', 2.0); a.seek(3.3); go('n', 4.0);
        beginTest("shift+N / shift+B: by marker");
        a.seek(0.0); go('n', 2.5, kShift); go('n', 5.0, kShift); go('n', 5.0, kShift); go('b', 2.5, kShift); go('b', 2.5, kShift);
        beginTest("shift+enter: from the start to the playhead");
        a.seek(3.0);
        press(juce::KeyPress::returnKey, kShift);
        near(a.timeline().getSelectionStart(), 0.0, "start"); near(a.timeline().getSelectionEnd(), 3.0, "end", 1.0e-3);
        beginTest("+ / -: taken by the app, a tap alone changes nothing");   // 動かすのは押し続けている間 (本物のキーの状態を見る)
        const auto before = state();
        for (auto t : { ';', '+', '-' }) expect(press(t, 0, (juce::juce_wchar) t));
        near(a.pos(), 3.0, "position", 1.0e-4); expect(state() == before);
    }

    void testGridAndView()
    {
        App a; build(a, "Grid");
        beginTest("shift+0 to 9: the grid");
        for (int d = 9; d >= 0; --d)
        {
            press('0' + d, kShift);
            expectEquals((int) a.settings().snapMode, d);
            expect(a.dirty() || d == 9, "saved with the song");
        }
        beginTest("shift+F: the whole song fits");
        a.timeline().setHorizontalZoom(4000.0);
        press('f', kShift, 'F');
        expectLessThan(6.0 * 2.0 * a.timeline().getHorizontalZoom(), (double) a.timeline().getWidth() + 1.0, "everything is visible");
        near(a.timeline().getScrollX(), 0.0, "from the start");
        beginTest("[ / ]: the height of the selected tracks");
        a.headers().setSelectedTracks({ Vocal, Guide });
        auto both = [&](int h) { expectEquals(track(Vocal)->getMainHeight(), h); expectEquals(track(Guide)->getMainHeight(), h); };
        press('[', 0, '['); both(Track::maxHeight);     press('[', 0, '['); both(Track::defaultHeight);
        press(']', 0, ']'); both(Track::minHeight);     press(']', 0, ']'); both(Track::defaultHeight);
        expect(track(Midi)->getMainHeight() == Track::defaultHeight, "other tracks keep their height");
    }

    void testTracks()
    {
        App a; build(a, "Tracks");
        beginTest("up / down: the selected track, skipping what is hidden in a closed folder");
        for (const auto [up, down] : { std::pair<int, int> { juce::KeyPress::upKey, juce::KeyPress::downKey }, { juce::KeyPress::numberPad8, juce::KeyPress::numberPad2 } })
        {
            select(Vocal);
            for (int want : { (int) Guide, (int) Folder, (int) Midi, (int) Midi }) { press(down); expectEquals(selected(), want); }
            for (int want : { (int) Folder, (int) Guide, (int) Vocal, (int) Vocal }) { press(up); expectEquals(selected(), want); }
            expect(a.headers().getSelectedTrackIndices() == std::set<int> { Vocal }, "shown as selected");
        }
        track(Folder)->setFolderOpen(true); select(Folder); press(juce::KeyPress::downKey); expectEquals(selected(), (int) Child);

        beginTest("shift+S / M: solo and mute, with undo");
        select(Guide);
        press('s', kShift, 'S'); expect(track(Guide)->isSoloed()); press('z', kCmd); expect(! track(Guide)->isSoloed(), "undo solo");
        press('m', kShift, 'M'); expect(track(Guide)->isMuted());  press('z', kCmd); expect(! track(Guide)->isMuted(), "undo mute");
        press('m', kShift, 'M'); press('m', kShift, 'M'); expect(! track(Guide)->isMuted());
        expect(! track(Vocal)->isMuted() && ! track(Vocal)->isSoloed(), "only the selected track");

        beginTest("shift+R / I: only on tracks that can record sound");
        press('r', kShift, 'R'); expect(track(Guide)->isRecArmed());  press('r', kShift, 'R'); expect(! track(Guide)->isRecArmed());
        press('i', kShift, 'I'); expect(track(Guide)->isInputMonitor());
        a.seek(0.0); FlowDevice::get().takeOutputPeak();
        expect(waitFor([] { return FlowDevice::get().takeOutputPeak() > 0.001f; }), "the voice is heard right away");
        press('i', kShift, 'I'); expect(! track(Guide)->isInputMonitor());
        for (int i : { (int) Folder, (int) Midi })
        {
            select(i); press('r', kShift, 'R'); press('i', kShift, 'I');
            expect(! track(i)->isRecArmed() && ! track(i)->isInputMonitor(), "not on this kind of track");
        }

        beginTest("shift+T: the take list, or open / close on a folder");
        select(Vocal); const bool collapsed = track(Vocal)->isLanesCollapsed();
        press('t', kShift, 'T'); expect(track(Vocal)->isLanesCollapsed() != collapsed);
        press('t', kShift, 'T'); expect(track(Vocal)->isLanesCollapsed() == collapsed);
        select(Folder); const bool open = track(Folder)->isFolderOpen();
        press('t', kShift, 'T'); expect(track(Folder)->isFolderOpen() != open);
    }

    void testEditing()
    {
        App a; build(a, "Editing");
        auto& tv = a.timeline();
        auto selectGuide = [&](int k) { tv.setSelectionFocus(Guide, 0); const auto c = sortedClips(track(Guide), 0)[(size_t) k]; tv.setSelectionRange(c->getStartPosition(), c->getEndPosition(), true); };
        auto start = [&](int t, int k) { const auto c = sortedClips(track(t), 0); return k < (int) c.size() ? c[(size_t) k]->getStartPosition() : -1.0; };

        beginTest("cmd+A, then delete: everything visible, sound and MIDI");
        track(Vocal)->setLanesCollapsed(true);
        press('a', kCmd);
        expect(tv.hasSelectedClip() && tv.hasSelectedMidiClip());
        edits("delete all", [&] { press('a', kCmd); press(juce::KeyPress::deleteKey); }, [&]
        {
            expectEquals(clipCount(track(Vocal), 0) + clipCount(track(Guide), 0) + track(Midi)->getMidiClipCount(), 0);
            expectEquals(takeCount(track(Vocal)), 2, "hidden takes stay");
        });
        edits("backspace", [&] { press('a', kCmd); press(juce::KeyPress::backspaceKey); });

        beginTest("left / right: nudge");
        for (auto [code, mods, by] : std::vector<std::tuple<int, int, double>> { { juce::KeyPress::rightKey, 0, 0.01 }, { juce::KeyPress::leftKey, 0, -0.01 }, { juce::KeyPress::rightKey, kShift, 0.1 }, { juce::KeyPress::leftKey, kShift, -0.1 } })
            edits("nudge", [&, c = code, m = mods] { tv.clearSelectionsAfterExternalEdit(); selectOnly(Vocal); press(c, m); }, [&, d = by] { near(start(Vocal, 0), 1.0 + d, "moved", 1.0e-4); });

        beginTest("delete: with a range only the inside goes");
        edits("delete range", [&] { tv.setSelectionFocus(Vocal, 0); tv.setSelectionRange(2.0, 3.0, true); press(juce::KeyPress::deleteKey); }, [&]
        {
            const auto c = sortedClips(track(Vocal), 0);
            expectEquals((int) c.size(), 2);
            if (c.size() == 2) { near(c[0]->getEndPosition(), 2.0, "left end", 1.0e-4); near(c[1]->getStartPosition(), 3.0, "right start", 1.0e-4); }
        });

        beginTest("cmd+C / X / V / D");
        selectGuide(0); press('c', kCmd);
        a.seek(6.0); select(Guide);
        edits("paste", [&] { press('v', kCmd); }, [&] { expectEquals(clipCount(track(Guide), 0), 3); near(start(Guide, 2), 6.0, "at the playhead", 1.0e-4); });
        select(Folder);
        edits("paste with a folder selected", [&] { press('v', kCmd); }, [&] { expectEquals(clipCount(track(Folder), 0), 0, "never into a folder"); });
        select(Guide);
        edits("cut", [&] { selectGuide(1); press('x', kCmd); }, [&] { expectEquals(clipCount(track(Guide), 0), 1); });
        a.seek(8.0);
        edits("paste what was cut", [&] { press('v', kCmd); }, [&] { near(start(Guide, 2), 8.0, "at the playhead", 1.0e-4); });
        edits("repeat", [&] { tv.clearSelectionsAfterExternalEdit(); selectOnly(Vocal); press('d', kCmd); }, [&] { expectEquals(clipCount(track(Vocal), 0), 2); near(start(Vocal, 1), 4.0, "right after", 1.0e-4); });

        beginTest("F: fades, X: crossfade, delete: the crossfade first");
        edits("fades", [&] { tv.setSelectionFocus(Vocal, 0); tv.setSelectionRange(0.5, 1.5, true); press('f', 0, 'f'); }, [&] { near(mainClip(track(Vocal))->getFadeInSecs(), 0.5, "fade in", 1.0e-3); });
        edits("crossfade", [&] { tv.setSelectionFocus(Guide, 0); tv.setSelectionRange(1.8, 2.2, true); press('x', 0, 'x'); }, [&]
        {
            const auto c = sortedClips(track(Guide), 0);
            expect(c.size() == 2 && c[0]->getEndPosition() > c[1]->getStartPosition() + 0.02, "they overlap");
        });
        const auto before = state();
        tv.clearSelectionsAfterExternalEdit(); tv.setSelectionRange(0.0, 0.0, false);
        for (auto& k : { std::pair<int, int> { 'f', 0 }, { 'x', 0 }, { juce::KeyPress::deleteKey, 0 }, { juce::KeyPress::leftKey, 0 }, { 'd', kCmd }, { 'p', 0 } }) press(k.first, k.second);
        expect(state() == before, "nothing selected, nothing happens");

        beginTest("cmd+Y is redo too");
        select(Guide); press('m', kShift, 'M'); press('z', kCmd); expect(! track(Guide)->isMuted()); press('y', kCmd); expect(track(Guide)->isMuted());
    }
    void selectOnly(int t)   // そのトラックの本線のクリップを選ぶ (範囲選択は残さない)
    {
        auto* c = mainClip(track(t));
        clickAt(c->getStartPosition() + c->getDuration() * 0.5, t);
    }
    void clickAt(double secs, int t, int lane = 0, int mods = 0)
    {
        auto& tv = app->timeline();
        tv.setSelectionRange(0.0, 0.0, false);
        const double pps = tv.getHorizontalZoom() * 2.0;
        const juce::Point<int> at { (int) (secs * pps - tv.getScrollX()),
                                    tv.getRuler().getDesiredHeight() + app->tracks().getTrackY(t) - tv.getScrollY() + track(t)->getLaneTop(lane) + track(t)->getLaneRowHeight(lane) * 3 / 4 };
        const auto now = juce::Time::getCurrentTime();
        auto ev = [&](bool down) { return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), at.toFloat(), juce::ModifierKeys((down ? (int) juce::ModifierKeys::leftButtonModifier : 0) | mods),
                                                           juce::MouseInputSource::defaultPressure, 0, 0, 0, 0, &tv, &tv, now, at.toFloat(), now, 1, false); };
        juce::Component& view = tv;
        view.mouseMove(ev(false)); view.mouseDown(ev(true)); view.mouseUp(ev(true));
        tv.setSelectionRange(0.0, 0.0, false);
        if (mods == 0) expect(tv.hasSelectedClip(), "the clip is selected");
    }

    void checkTakeHighlight(TimelineView& tv)
    {
        tv.setSelectionRange(0.0, 0.0, false);
        const auto& layout = tv.getScene().layout;
        const auto area = tv.getLocalBounds();
        tv.setHighlightUsedTakes(false);
        const auto plain = tv.createComponentSnapshot(area);
        tv.setHighlightUsedTakes(true);
        const auto marked = tv.createComponentSnapshot(area);
        // 名前・波形・グリッド線から離れた背景を比較する
        const auto change = [&](double seconds, int lane)
        {
            const int x = (int) layout.xOf(seconds), y = layout.laneSpan(Vocal, lane).top + 5;
            return plain.getPixelAt(x, y).getBrightness() - marked.getPixelAt(x, y).getBrightness();
        };
        expect(change(1.83, 1) > 0.04f && change(3.17, 1) > 0.04f, "dim both sides of the used range");
        expect(change(2.63, 1) == 0.0f, "keep the used background");
        expect(change(2.63, 2) > 0.04f, "dim unused takes");
        expect(change(2.63, 0) == 0.0f && change(0.83, 1) == 0.0f, "leave main lane and empty space alone");

        saveTakeImage(tv, "takes.png");
    }
    void saveTakeImage(TimelineView& tv, const char* name)
    {
        const auto dir = juce::SystemStats::getEnvironmentVariable("UTAWAVE_TAKE_IMAGE", {});
        if (dir.isEmpty()) return;
        const auto& layout = tv.getScene().layout;
        const int top = layout.laneSpan(Vocal, 1).top - 40;
        const juce::Rectangle<int> crop { (int) layout.xOf(0.9), top, (int) layout.widthOf(3.2), layout.laneSpan(Vocal, 2).bottom() - top };
        juce::FileOutputStream out(juce::File(dir).getChildFile(name));
        expect(out.openedOk() && out.setPosition(0) && out.truncate().wasOk()
               && juce::PNGImageFormat().writeImageToStream(tv.createComponentSnapshot(crop, true, 2.0f), out));
    }

    void testTakes()
    {
        App a; build(a, "Takes");
        track(Vocal)->setColour(juce::Colour(0xffa45d90));
        auto& tv = a.timeline();
        beginTest("option+up / down: compare takes, shift+up: use this take");
        track(Vocal)->setLanesCollapsed(false);
        tv.setSelectionFocus(Vocal, 0); tv.setSelectionRange(2.0, 3.0, true);
        press(juce::KeyPress::downKey, kAlt); expectEquals(tv.getSelectionFocusLane(), 1);
        press(juce::KeyPress::downKey, kAlt); expectEquals(tv.getSelectionFocusLane(), 2);
        press(juce::KeyPress::downKey, kAlt); expectEquals(tv.getSelectionFocusLane(), 2, "stops at the last take");
        press(juce::KeyPress::upKey, kAlt);   expectEquals(tv.getSelectionFocusLane(), 1);
        expectEquals(selected(), (int) Vocal, "the selected track does not change");
        edits("use take", [&] { tv.setSelectionFocus(Vocal, 1); tv.setSelectionRange(2.0, 3.0, true); press(juce::KeyPress::upKey, kShift); }, [&]
        {
            bool found = false;
            for (auto* c : sortedClips(track(Vocal), 0)) found = found || (c->getFile().getFileName() == "tone1.wav" && c->getStartPosition() < 2.1 && c->getEndPosition() > 2.9);
            expect(found, "the take is on the main lane");
            expectEquals(clipCount(track(Vocal), 1), 1, "the take itself stays");
            checkTakeHighlight(tv);
        });
        testSwapFromClip(tv);
        beginTest("shift+S on a take lane: solo that take");
        tv.setSelectionFocus(Vocal, 1); tv.setSelectionRange(2.0, 3.0, true);
        press('s', kShift, 'S'); expect(track(Vocal)->getLane(1)->soloed && ! track(Vocal)->isSoloed());
        press('s', kShift, 'S'); expect(! track(Vocal)->getLane(1)->soloed);
    }

    // 一番上の行の波形を選ぶ → Option+↓ でテイクの同じ所 → Shift+↑ で差し替え
    void testSwapFromClip(TimelineView& tv)
    {
        beginTest("option+up / down with a clip selected: the same part of the takes");
        auto* vocal = track(Vocal);
        const auto clipAt = [&](double secs) { AudioClip* found = nullptr; for (auto* c : sortedClips(vocal, 0)) if (c->getStartPosition() < secs && c->getEndPosition() > secs) found = c; return found; };
        const auto pick = [&](double secs) { clickAt(secs, Vocal); expect(tv.hasSelectedClip() && ! tv.hasSelectionRange(), "only the clip is selected"); };

        tv.setSelectionFocus(Vocal, 1); tv.setSelectionRange(2.0, 3.0, true); press(juce::KeyPress::upKey, kShift);
        expectEquals(clipCount(vocal, 0), 3);

        pick(2.5); press(juce::KeyPress::upKey, kAlt);
        expect(tv.hasSelectedClip() && ! tv.hasSelectionRange(), "nothing above the main lane");
        vocal->setLanesCollapsed(true); press(juce::KeyPress::downKey, kAlt);
        expect(tv.hasSelectedClip() && ! tv.hasSelectionRange(), "nothing while the takes are closed");
        vocal->setLanesCollapsed(false); tv.refresh();

        const auto before = state();
        pick(2.5); press(juce::KeyPress::downKey, kAlt);
        expect(! tv.hasSelectedClip() && tv.hasSelectionRange(), "the clip became a range");
        expectEquals(tv.getSelectionFocusTrack(), (int) Vocal); expectEquals(tv.getSelectionFocusLane(), 1);
        saveTakeImage(tv, "take_range.png");
        near(tv.getSelectionStart(), 2.0, "start", 1.0e-3); near(tv.getSelectionEnd(), 3.0, "end", 1.0e-3);
        expectEquals(selected(), (int) Vocal, "the selected track does not change");
        press(juce::KeyPress::downKey, kAlt); expectEquals(tv.getSelectionFocusLane(), 2);
        press(juce::KeyPress::upKey, kAlt); press(juce::KeyPress::upKey, kAlt); expectEquals(tv.getSelectionFocusLane(), 0, "and back to the main lane");
        expect(state() == before, "selecting changes nothing in the song");

        // 選び直して何度差し替えても、範囲が広がらない・隣が欠けない
        const auto swapAgain = [&](const char* what)
        {
            double from = 0.0, to = 0.0;
            for (int i = 0; i < 6; ++i)
            {
                const int take = 2 - i % 2;
                pick(2.5); for (int n = 0; n < take; ++n) press(juce::KeyPress::downKey, kAlt);
                if (i <= 1) { from = tv.getSelectionStart(); to = tv.getSelectionEnd(); }   // 1 回目のつなぎ目までは伸びてよい
                near(from, 2.0, what, 0.016); near(to, 3.0, what, 0.016);
                near(tv.getSelectionStart(), from, what, 1.0e-4); near(tv.getSelectionEnd(), to, what, 1.0e-4);
                press(juce::KeyPress::upKey, kShift);
                expectEquals(clipCount(vocal, 0), 3, "replaced, not added");
                auto* now = clipAt(2.5);
                expect(now != nullptr && now->getFile().getFileName() == "tone" + juce::String(take) + ".wav", "the other take is used");
                const auto all = sortedClips(vocal, 0);
                for (size_t k = 0; k + 1 < all.size(); ++k) near(all[k]->getEndPosition() - all[k + 1]->getStartPosition(), 0.03, "the joint", 1.0e-3);
            }
        };
        swapAgain("after using a take");
        for (int i = 0; i < 7; ++i) press('z', kCmd);
        expectEquals(clipCount(vocal, 0), 1, "undone one by one");

        // 切り分けただけの波形 (つなぎ目に重なりが無い)
        clickAt(2.0, Vocal, 0, kAlt); clickAt(3.0, Vocal, 0, kAlt); expectEquals(clipCount(vocal, 0), 3, "cut in three");
        swapAgain("after cutting");
        for (int i = 0; i < 8; ++i) press('z', kCmd);
        expectEquals(clipCount(vocal, 0), 1, "undone again");

        // 下のテイクの波形から始める
        clickAt(2.5, Vocal, 2); press(juce::KeyPress::upKey, kAlt); expectEquals(tv.getSelectionFocusLane(), 1);
        near(tv.getSelectionStart(), 1.0, "start", 1.0e-3); near(tv.getSelectionEnd(), 4.0, "end", 1.0e-3);
    }

    static juce::DialogWindow* window(const char* title)
    {
        for (int i = 0; i < juce::TopLevelWindow::getNumTopLevelWindows(); ++i)
            if (auto* d = dynamic_cast<juce::DialogWindow*>(juce::TopLevelWindow::getTopLevelWindow(i)))
                if (d->isVisible() && d->getName() == juce::String::fromUTF8(title)) return d;
        return nullptr;
    }
    static void closeWindows()
    {
        for (int guard = 0; guard < 10; ++guard)
        {
            juce::DialogWindow* open = nullptr;
            for (int i = 0; i < juce::TopLevelWindow::getNumTopLevelWindows(); ++i)
                if (auto* d = dynamic_cast<juce::DialogWindow*>(juce::TopLevelWindow::getTopLevelWindow(i)); d != nullptr && d->isVisible()) open = d;
            if (open == nullptr) return;
            if (open->isCurrentlyModal(false)) open->exitModalState(0); else open->closeButtonPressed();
            pump(40);
        }
    }

    void testFilesAndWindows()
    {
        App a; build(a, "Files");
        beginTest("cmd+S: saves");
        track(Guide)->setVolume(-7.0f); a.headers().onTrackChanged();
        expect(a.dirty());
        press('s', kCmd);
        expect(! a.dirty());
        expect(songState(file).contains("-7"), "written to the file");

        beginTest("cmd+E, cmd+comma, cmd+/: the windows open and close");
        press('e', kCmd);  expect(waitFor([] { return window(u8"書き出し") != nullptr; }), "export");      closeWindows();
        press(',', kCmd);  expect(waitFor([] { return window(u8"環境設定") != nullptr; }), "preferences"); closeWindows();
        auto& list = FLOW_GET(a.mc, shortcutsWindow);
        press('/', kCmd);          expect(list != nullptr, "the list opens");
        press('/', kCmd);          expect(list == nullptr, "pressing again closes it");
        press('?', kCmd | kShift); expect(list != nullptr);
        if (list != nullptr) { list->escapeKeyPressed(); expect(list == nullptr, "escape closes it"); }

       #if JUCE_MAC   // OS の選ぶ画面は、出る前に取りやめる (Windows では作った時点で出てしまうため見ない)
        beginTest("cmd+O, cmd+I, cmd+shift+S: ask for a file");
        for (auto& k : allKeys())
            if (opensFilePicker(k))
            {
                auto& chooser = a.fileChooser();
                chooser.reset();
                press(k.code, k.mods);
                expect(chooser != nullptr, juce::String("no file picker: ") + juce::String::fromUTF8(k.name));
                chooser.reset();
                pump(30);
            }
        beginTest("cmd+O with unsaved changes asks first");
        a.headers().onTrackChanged();
        answering({ { u8"変更を保存しますか?", u8"キャンセル" } }, [&] { press('o', kCmd); });
        expect(a.fileChooser() == nullptr && a.dirty(), "cancelled");
       #endif
    }

    // 全部のキーを続けて押す (ファイルを選ぶ画面を出すものは除く)
    void pressAll(const juce::String& where, const juce::StringArray& except = {})
    {
        for (auto& k : allKeys())
        {
            if (opensFilePicker(k) || except.contains(juce::String::fromUTF8(k.name))) continue;
            press(k.code, k.mods, k.text);
            closeWindows();
            pump(5);
        }
        expectNoDialog(where);
    }

    void testEveryKeyEverywhere()
    {
        const juce::StringArray noRecord { "R" };   // 録音の準備の案内が出る (FlowTests で確認済み)
        {
            beginTest("every key in an empty song");
            App a; app = &a; file = projectPath("Empty"); create(a, file);
            pressAll("empty song", noRecord);
            expectEquals(a.tracks().getTrackCount(), 0); expect(! a.playing() && ! a.recording());
        }
        {
            App a; build(a, "Every");
            for (int i = 0; i < 5; ++i)
            {
                beginTest("every key with track " + juce::String(i) + " selected, then undo everything");
                select(i); a.undo().clearUndoHistory();
                const auto before = state();
                press('a', kCmd);
                a.seek(1.5);
                pressAll("track " + juce::String(i), noRecord);
                while (a.undo().canUndo()) press('z', kCmd);
                expect(state() == before, "undo everything: " + firstDifference(before, state()));
            }

            beginTest("while a job is running, and while dragging: nothing happens");
            select(Guide); a.seek(1.5); press('a', kCmd);
            const auto before = state();
            const double pos = a.pos();
            { const ModalTaskGuard busy; pressAll("busy"); expect(! a.playing() && ! a.recording()); }
            expect(state() == before, "a job is running"); near(a.pos(), pos, "position");
            {
                const juce::ScopedValueSetter<juce::ModifierKeys> held(juce::ModifierKeys::currentModifiers, juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier));
                for (auto& k : allKeys())   // 案内や窓の応答待ちを挟まない (マウスを押したままにするため)
                    if (k.code != juce::KeyPress::spaceKey && ! (k.code == 's' && k.mods == 0)) expect(press(k.code, k.mods, k.text), "taken");
                press(juce::KeyPress::spaceKey, 0, ' '); expect(a.playing(), "play still works while dragging");
                press('s', 0, 's'); expect(! a.playing(), "and stop");
            }
            expect(state() == before, "dragging: " + firstDifference(before, state()));

            beginTest("while recording: the recording survives every key");
            a.arm(track(Child)); select(Child); a.seek(0.0);
            press('r', 0, 'r');
            expect(a.recording()); a.waitForPosition(0.3);
            const juce::StringArray stopping { "Space", "S", "R", "Q", "Home / 0 / Return", "Shift+R" };   // 止める・録り直すキー
            pressAll("recording", stopping);
            expect(a.recording(), "still recording");
            a.waitForPosition(a.pos() + 0.2);
            press('r', 0, 'r'); pump(60);
            expect(! a.recording());
            auto* c = mainClip(track(Child));
            expect(c != nullptr, "recorded");
            if (c != nullptr) { near(c->getStartPosition(), 0.0, "start", 1.0e-4); expectGapless(c->getFile()); expectInPlace(c); }
        }
    }
};
static ShortcutTests shortcutTests;
