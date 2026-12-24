// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 「全部のキー × 全部の修飾キー」の働きを一覧にして、基準 (Tests/golden/keys_*.txt) と比べるテスト。
// ショートカットを足した / 変えた時に、別の組み合わせ (Cmd+Shift+… など) まで一緒に変わっていないかが分かる。
//   意図した変更なら UTAWAVE_UPDATE_GOLDEN=1 UTAWAVE_TEST_FILTER="every key" UtawaveFlowTests で基準を書き直す。
//   UTAWAVE_KEY_TRACE=<ファイル> を付けると、押した後の曲の中身まで含めた記録を書き出す (コードの整理の前後で比べる用)。
// キーの組み合わせの意味が違う (Ctrl = Cmd) Windows では、記録を取らず壊れないことだけを見る。

#include "FlowCommon.h"

namespace peek
{
    FLOW_EXPOSE(fileChooser,        std::unique_ptr<juce::FileChooser> MainComponent::*)
    FLOW_EXPOSE(selectedTrackIndex, int MainComponent::*)
    FLOW_EXPOSE(moveTracksToFolder, void (MainComponent::*)(const std::vector<int>&, int))
}

class KeyMatrixTests : public FlowTest
{
public:
    enum Scene { Clip, Range, Nothing };
    KeyMatrixTests(const char* name, Scene s) : FlowTest(juce::String("every key: ") + name), sceneName(name), scene(s) {}

    void runTest() override
    {
        dialogs.reset();   // 出た案内は、このテストが自分で見て閉じる
        App a; app = &a;
        file = projectPath("Keys");
        create(a, file);
        build();
        beginTest("every key with every modifier");
        juce::StringArray effects, trace;
        for (int mods : { 0, kShift, kCmd, kCmd | kShift, kAlt, kAlt | kShift, kCmd | kAlt, kCmd | kAlt | kShift })
            for (auto& k : keys())
            {
                // ファイルを選ぶ OS の画面を出すものは押さない (ShortcutTests が見ている)
                if ((mods & kCmd) != 0 && (k.first == 'i' || k.first == 'o' || (k.first == 's' && (mods & kShift) != 0))) continue;
                const auto name = juce::String(mods & kCmd ? "Cmd+" : "") + (mods & kAlt ? "Alt+" : "") + (mods & kShift ? "Shift+" : "") + k.second;
                const auto e = pressOne(k.first, mods);
                if (e.effect.isNotEmpty()) effects.add(name + ": " + e.effect);
                trace.add(name + ": " + e.effect + " | " + e.detail);
            }
       #if JUCE_MAC
        compare(effects);
        if (const auto out = juce::SystemStats::getEnvironmentVariable("UTAWAVE_KEY_TRACE", {}); out.isNotEmpty())
            juce::File(out + "." + sceneName.replaceCharacter(' ', '_')).replaceWithText(trace.joinIntoString("\n") + "\n");
       #endif
    }

private:
    static constexpr int kCmd = juce::ModifierKeys::commandModifier, kShift = juce::ModifierKeys::shiftModifier, kAlt = juce::ModifierKeys::altModifier;
    const juce::String sceneName;
    const Scene scene;
    juce::File file;
    App* app {};
    juce::String before;     // 押す前の状態
    bool stale { true };     // 曲を開き直す必要がある

    static const std::vector<std::pair<int, juce::String>>& keys()
    {
        static const auto v = []
        {
            using K = juce::KeyPress;
            std::vector<std::pair<int, juce::String>> k;
            for (char c = 'a'; c <= 'z'; ++c) k.push_back({ c, juce::String::charToString((juce::juce_wchar) (c - 32)) });
            for (char c = '0'; c <= '9'; ++c) k.push_back({ c, juce::String::charToString((juce::juce_wchar) c) });
            for (char c : { '[', ']', ',', '.', '/', '?', ';', '+', '-', '=', '!', '"', '#', '$', '%', '&', '\'', '(', ')', '*', '^', '@' }) k.push_back({ c, juce::String::charToString((juce::juce_wchar) c) });
            for (auto& [code, n] : std::vector<std::pair<int, const char*>> {
                     { K::spaceKey, "Space" }, { K::returnKey, "Return" }, { K::escapeKey, "Esc" }, { K::tabKey, "Tab" }, { K::deleteKey, "Delete" }, { K::backspaceKey, "Backspace" },
                     { K::upKey, "Up" }, { K::downKey, "Down" }, { K::leftKey, "Left" }, { K::rightKey, "Right" }, { K::homeKey, "Home" }, { K::endKey, "End" }, { K::pageUpKey, "PageUp" }, { K::pageDownKey, "PageDown" },
                     { K::numberPad0, "Num0" }, { K::numberPad2, "Num2" }, { K::numberPad8, "Num8" }, { K::numberPadAdd, "Num+" }, { K::numberPadSubtract, "Num-" }, { K::F1Key, "F1" } })
                k.push_back({ code, n });
            return k;
        }();
        return v;
    }

    // ボーカル (本線 + テイク 2 本) / ガイド (接する 2 つ) / 閉じたフォルダとその中 / MIDI / マーカー 2 つ
    void build()
    {
        auto& a = *app;
        const auto tone = [&](int i) { return file.getParentDirectory().getChildFile("Audio").getChildFile("tone" + juce::String(i) + ".wav"); };
        for (int i = 0; i < 4; ++i) writeTone(tone(i), 6.0, 300.0 + 100.0 * i);
        auto* vocal = a.addTrack();
        vocal->addClipToLane0(tone(0), 1.0, 3.0);
        for (int i = 1; i <= 2; ++i) vocal->ensureLane(i)->addClip(tone(i), 1.0, 3.0, vocal->getFormatManager(), vocal->getThumbnailCache());
        vocal->setLanesCollapsed(false);
        auto* guide = a.addTrack();
        guide->addClipToLane0(tone(3), 0.0, 2.0); guide->addClipToLane0(tone(0), 2.0, 2.0)->setFileOffset(1.0);
        a.headers().onAddFolderTrack(); a.addTrack(); a.headers().onAddMidiTrack();
        FLOW_GET(a.mc, moveTracksToFolder)({ 3 }, 2);
        a.tracks().getTrack(4)->addMidiClip(0.0, 2.0);
        a.tracks().getTrack(2)->setFolderOpen(false);
        a.headers().refresh();
        a.timeline().addMarkersNoEdit({ { 2.5, "A" }, { 5.0, "B" } });
        a.saveTo(file);
    }

    // 同じ状態から始める: 曲を開き直し、選択と再生位置を決まった所へ
    void prepare()
    {
        auto& a = *app; auto& tv = a.timeline();
        if (a.dirty()) a.saveTo(file.getSiblingFile("Changed.uta"));   // 「保存しますか」を出さない
        expect(a.mc.openExistingProject(file));
        a.undo().clearUndoHistory();
        FLOW_GET(a.mc, loopStartSecs) = 0.0; FLOW_GET(a.mc, loopEndSecs) = 0.0; FLOW_GET(a.mc, loopActive) = false;
        a.toolbar().onSnapModeSelected(3);   // 1/4
        tv.clearSelectionsAfterExternalEdit(); tv.setSelectionRange(0.0, 0.0, false); tv.setHorizontalZoom(60.0);
        a.headers().setSelectedTrack(scene == Nothing ? -1 : 0); FLOW_GET(a.mc, selectedTrackIndex) = scene == Nothing ? -1 : 0;
        a.seek(3.0);
        if (scene == Clip)
        {
            auto* t = a.tracks().getTrack(0);
            clickAt(tv, { (int) (2.5 * tv.getHorizontalZoom() * 2.0 - tv.getScrollX()), tv.getRuler().getDesiredHeight() - tv.getScrollY() + t->getLaneTop(0) + t->getLaneRowHeight(0) * 3 / 4 });
            expect(tv.hasSelectedClip(), "the clip is selected");
            tv.copySelectedClips();   // 貼り付けるものがある
        }
        if (scene == Range) { tv.setSelectionFocus(0, 1); tv.setSelectionRange(1.5, 2.5, true); }
        a.saveTo(file);   // 開き直しただけで変わる分 (画面の見え方など) は、押す前に済ませる
        before = look();
        stale = false;
    }

    // 曲の中身 / 選択 / 位置 / 画面を 1 行ずつ (名前: 値)
    juce::String look()
    {
        auto& a = *app; auto& tv = a.timeline();
        const auto copy = file.getSiblingFile("Look.uta");
        juce::StringArray v;
        const auto num = [](double x) { return juce::String(x, 4); };
        const bool wasDirty = a.dirty();
        a.saveTo(copy); FLOW_GET(a.mc, currentProjectFile) = file; FLOW_GET(a.mc, projectDirty) = wasDirty;
        v.add("song: " + juce::String::toHexString(songState(copy).hashCode64()));
        juce::String arm, height, tracks, rows;
        for (int i = 0; i < a.tracks().getTrackCount(); ++i)
        {
            auto* t = a.tracks().getTrack(i);
            arm << (int) t->isRecArmed() << (int) t->isInputMonitor() << " "; height << t->getTotalHeight() << " ";
        }
        for (int i : a.headers().getSelectedTrackIndices()) tracks << i << " ";
        for (auto& r : tv.getSession().range.rows()) rows << r.track << "/" << r.lane << " ";
        v.add("arm: " + arm); v.add("height: " + height);
        v.add("track: " + tracks + "(" + juce::String(FLOW_GET(a.mc, selectedTrackIndex)) + ")");
        v.add("selection: " + juce::String((int) tv.hasSelectedClip()) + (tv.hasSelectedMidiClip() ? "m" : "") + (tv.hasSelectedCrossfade() ? "x" : ""));
        v.add("range: " + num(tv.getSelectionStart()) + " " + num(tv.getSelectionEnd()) + " " + rows);
        v.add("position: " + num(a.pos()));
        v.add("loop: " + num(FLOW_GET(a.mc, loopStartSecs)) + " " + num(FLOW_GET(a.mc, loopEndSecs)) + " " + juce::String((int) FLOW_GET(a.mc, loopActive)));
        v.add("grid: " + juce::String((int) a.settings().snapMode));
        v.add("view: " + num(tv.getHorizontalZoom()) + " " + num(tv.getScrollX()) + " " + juce::String(tv.getScrollY()));
        v.add("click: " + juce::String((int) a.toolbar().isMetronomeActive()));
        v.add("unsaved: " + juce::String((int) wasDirty));
        return v.joinIntoString("\n");
    }

    struct Effect { juce::String effect, detail; };
    Effect pressOne(int code, int mods)
    {
        auto& a = *app;
        if (stale) prepare();
        // 実際に届く文字: 修飾が無い / Shift だけの時に付く
        const auto text = (mods & (kCmd | kAlt)) == 0 && code >= 32 && code < 127 ? (juce::juce_wchar) ((mods & kShift) != 0 && code >= 'a' && code <= 'z' ? code - 32 : code) : 0;
        const bool used = a.mc.keyPressed(juce::KeyPress(code, mods, text), nullptr);
        settle(1);   // 少し後に出る案内もここで出す
        juce::StringArray what;
        const bool played = a.playing(), recorded = a.recording();
        if (played || recorded) { a.pressStop(); pump(60); what.add(recorded ? "record" : "play"); }
        while (auto* d = currentDialog())
        {
            const juce::Component::SafePointer<juce::Component> alive(d);
            what.add("asks " + d->getName());
            d->exitModalState(0);
            waitFor([&] { return alive == nullptr; });
        }
        while (auto* w = [] { juce::DialogWindow* found = nullptr; for (int i = 0; i < juce::TopLevelWindow::getNumTopLevelWindows(); ++i) if (auto* x = dynamic_cast<juce::DialogWindow*>(juce::TopLevelWindow::getTopLevelWindow(i)); x != nullptr && x->isVisible()) found = x; return found; }())
        {
            const juce::Component::SafePointer<juce::Component> alive(w);
            what.add("window " + w->getName());
            if (w->isCurrentlyModal(false)) w->exitModalState(0); else w->closeButtonPressed();
            waitFor([&] { return alive == nullptr; });
        }
        expect(FLOW_GET(a.mc, fileChooser) == nullptr, "a file picker was opened"); FLOW_GET(a.mc, fileChooser).reset();
        juce::String detail;
        if (! recorded)   // 録音は毎回違う中身になる
        {
            const auto now = look();
            const auto x = juce::StringArray::fromLines(before), y = juce::StringArray::fromLines(now);
            for (int i = 0; i < x.size(); ++i)
                if (x[i] != y[i] && ! (played && x[i].startsWith("position")))
                {
                    what.add(x[i].upToFirstOccurrenceOf(":", false, false));
                    detail << y[i] << "; ";
                }
            stale = now != before;
        }
        else stale = true;
        if (used && what.isEmpty()) what.add("nothing");   // 受け取ったが、この場面では変わるものが無い
        return { what.joinIntoString(", ") + (! used && ! what.isEmpty() ? " (not consumed)" : ""), detail };
    }

    void compare(const juce::StringArray& got)
    {
        const auto golden = juce::File(juce::String::fromUTF8(UTAWAVE_TESTS_DIR)).getChildFile("golden").getChildFile("keys_" + sceneName.replaceCharacter(' ', '_') + ".txt");
        const juce::String head = "# What each key does here. Regenerate: UTAWAVE_UPDATE_GOLDEN=1 UTAWAVE_TEST_FILTER=\"every key\" UtawaveFlowTests";
        if (juce::SystemStats::getEnvironmentVariable("UTAWAVE_UPDATE_GOLDEN", {}) == "1")
        {
            golden.replaceWithText(head + "\n" + got.joinIntoString("\n") + "\n", false, false, "\n");
            logMessage("golden written: " + golden.getFullPathName());
            return;
        }
        auto want = juce::StringArray::fromLines(golden.loadFileAsString());
        want.removeString(head); want.removeEmptyStrings();
        expect(! want.isEmpty(), "no golden file: " + golden.getFullPathName());
        for (auto& w : want) if (! got.contains(w)) expect(false, "no longer: " + w);
        for (auto& g : got) if (! want.contains(g)) expect(false, "new: " + g);
        expectEquals(got.size(), want.size());
    }
};
static KeyMatrixTests keysWithClip("clip selected", KeyMatrixTests::Clip), keysWithRange("range on a take", KeyMatrixTests::Range), keysWithNothing("nothing selected", KeyMatrixTests::Nothing);
