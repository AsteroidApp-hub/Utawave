// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// ドラッグ&ドロップのテスト: 音声ファイルをタイムラインへ / INS のプラグインを別の枠・別のトラック・マスターへ。
// 落とす先の部品に、画面の上の位置で落とす (本物のマウスは動かさない)。

#include "FlowCommon.h"
#include "../../Source/Audio/builtin/BuiltInFactory.h"
#include "../../Source/Audio/builtin/BuiltInEffect.h"
#include "../../Source/UI/TrackHeaderView.h"
#include "../../Source/UI/MasterPanel.h"
#include "../../Source/VST/PluginChain.h"
#include "../../Source/UI/EffectEditor.h"

namespace peek
{
    FLOW_EXPOSE(masterPanel, MasterPanel MainComponent::*)

   #define DROP_EXPOSE(tag, owner, name, ...) \
    struct tag { using type = __VA_ARGS__; friend type access(tag); }; \
    template struct Expose<tag, &owner::name>;
    DROP_EXPOSE(ChipsTag, InsertRack, fxChips, juce::OwnedArray<juce::TextButton> InsertRack::*)
}

class DragDropTests : public FlowTest
{
public:
    DragDropTests(const char* name, void (DragDropTests::*what)()) : FlowTest(name), run(what) {}
    void runTest() override { (this->*run)(); }

    static std::vector<std::unique_ptr<DragDropTests>> all()
    {
        std::vector<std::unique_ptr<DragDropTests>> v;
        v.push_back(std::make_unique<DragDropTests>("dropping files on the timeline", &DragDropTests::testFiles));
        v.push_back(std::make_unique<DragDropTests>("dragging plugins", &DragDropTests::testPlugins));
        v.push_back(std::make_unique<DragDropTests>("random plugin drags", &DragDropTests::testRandomPlugins));
        return v;
    }

private:
    void (DragDropTests::*run)();
    using Details = juce::DragAndDropTarget::SourceDetails;

    // ── 音声ファイル ──
    static int timeToX(App& a, double sec) { return juce::roundToInt(a.timeline().getScene().layout.xOf(sec)); }
    static int trackY(App& a, int track)
    {
        return a.timeline().getScene().layout.area().getY() + a.tracks().getTrackY(track) - a.timeline().getScrollY() + 20;
    }
    bool drop(App& a, std::vector<juce::File> files, double sec, int y)
    {
        juce::StringArray names;
        for (auto& f : files) names.add(f.getFullPathName());
        auto& tv = a.timeline();
        if (! tv.isInterestedInFileDrag(names)) return false;
        const int x = timeToX(a, sec);
        tv.fileDragEnter(names, x, y);
        tv.filesDropped(names, x, y);
        settle();
        return true;
    }
    juce::String undoRedo(App& a, const juce::File& file, const juce::String& before)
    {
        const auto state = [&] { a.saveTo(file); return songState(file); };
        const auto after = state();
        a.pressUndo(); settle();
        auto d = firstDifference(before, state()); if (d.isNotEmpty()) return "undo: " + d;
        a.pressRedo(); settle();
        d = firstDifference(after, state()); if (d.isNotEmpty()) return "redo: " + d;
        return {};
    }

    void testFiles()
    {
        const auto file = projectPath("Drop");
        App a; create(a, file);
        a.settings().autoNormalizeOnImport = false;
        const auto one = root.getChildFile("one.wav"), two = root.getChildFile("two.wav"), other = root.getChildFile("other.wav");
        writeTone(one, 1.0); writeTone(two, 1.5, 330.0); writeTone(other, 1.0, 550.0, 44100.0);
        const auto text = root.getChildFile("notes.txt"); text.replaceWithText("x");
        const auto state = [&] { a.saveTo(file); return songState(file); };
        auto& tracks = a.tracks();
        a.settings().snapMode = SnapMode::Off;
        a.timeline().setAppSettings(a.settings());

        beginTest("drop: only files that can be read are accepted");
        expect(! drop(a, { text }, 0.0, 100), "a text file");
        expectEquals(tracks.getTrackCount(), 0);

        beginTest("drop: on an empty song makes a track from the beginning");
        auto before = state();
        expect(drop(a, { one }, 3.0, 200));
        expectEquals(tracks.getTrackCount(), 1); if (tracks.getTrackCount() != 1) return;
        expect(mainClip(tracks.getTrack(0)) != nullptr && mainClip(tracks.getTrack(0))->getStartPosition() == 0.0, "lined up at the beginning");
        expect(fileOf(mainClip(tracks.getTrack(0))).isAChildOf(file.getParentDirectory()), "copied into the project");
        expect(tracks.getTrack(0)->getName() == "one", "named after the file"); expect(one.existsAsFile(), "the original stays");
        expectEquals(undoRedo(a, file, before), juce::String());

        beginTest("drop: on a track goes where it was dropped");
        before = state();
        expect(drop(a, { two, text }, 2.0, trackY(a, 0)));   // 読めないファイルが混ざっていても、読めるものだけ
        auto clips = sortedClips(tracks.getTrack(0), 0);
        expect(tracks.getTrackCount() == 1 && clips.size() == 2); if (clips.size() != 2) return;
        expectWithinAbsoluteError(clips[1]->getStartPosition(), 2.0, 0.02);
        expectWithinAbsoluteError(clips[1]->getDuration(), 1.5, 0.001);
        expectEquals(undoRedo(a, file, before), juce::String());

        beginTest("drop: follows the grid");
        a.settings().snapMode = SnapMode::Bar; a.timeline().setAppSettings(a.settings());
        expect(drop(a, { one }, 6.3, trackY(a, 0)));
        clips = sortedClips(tracks.getTrack(0), 0); expect(clips.size() == 3 && clips[2]->getStartPosition() == 6.0, "on the bar line");
        a.pressUndo(); settle();
        a.settings().snapMode = SnapMode::Off; a.timeline().setAppSettings(a.settings());

        beginTest("drop: several files make one track each, also with another sample rate");
        before = state();
        expect(drop(a, { one, two, other }, 2.0, trackY(a, 0)));
        expectEquals(tracks.getTrackCount(), 4); if (tracks.getTrackCount() != 4) return;
        for (int i = 1; i < 4; ++i)
        {
            auto* c = mainClip(tracks.getTrack(i));
            expect(c != nullptr && c->getStartPosition() == 0.0, "all from the beginning");
            juce::AudioFormatManager fmt; fmt.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> r(fmt.createReaderFor(fileOf(c)));
            expect(r != nullptr && r->sampleRate == kSr, "converted to the song's rate");
        }
        expectEquals(undoRedo(a, file, before), juce::String());
        a.pressUndo(); settle();

        beginTest("drop: tracks that cannot hold sound are not used");
        a.headers().onAddMidiTrack(); a.headers().onAddClickTrack(); a.headers().onAddFolderTrack(); settle();
        const int n = tracks.getTrackCount();
        for (int i = 1; i < n; ++i)
        {
            expect(drop(a, { one }, 1.0, trackY(a, i)));
            expectEquals(tracks.getTrackCount(), n + 1, "a new track instead");
            expectEquals(clipCount(tracks.getTrack(i), 0), 0);
            a.pressUndo(); settle();
        }

        beginTest("drop: on the ruler, or on a track scrolled out of sight");
        for (int i = 0; i < 12; ++i) a.addTrack();
        settle();
        const int many = tracks.getTrackCount(), hidden = clipCount(tracks.getTrack(0), 0);
        a.timeline().scrollTrackIntoView(many - 1); settle();
        expect(a.timeline().getScrollY() > 60, "scrolled");
        expect(drop(a, { one }, 1.0, a.timeline().getScene().layout.area().getY() - 10));
        expectEquals(tracks.getTrackCount(), many + 1, "a new track, not the one hidden under the ruler");
        for (int i = 0; i < many; ++i) if (i != 0) expectEquals(clipCount(tracks.getTrack(i), 0), 0);
        expectEquals(clipCount(tracks.getTrack(0), 0), hidden);
        a.pressUndo(); settle();

        beginTest("drop: a broken file is reported and changes nothing");
        const auto bad = root.getChildFile("bad.wav"); bad.replaceWithText("not sound");
        before = state();
        answering({ { u8"インポート失敗", "OK" } }, [&] { drop(a, { bad }, 0.0, 200); });
        expectEquals(firstDifference(before, state()), juce::String());

        beginTest("drop: while recording, the take is kept and each step can be undone");
        auto* rec = a.addTrack(); a.arm(rec); a.seek(0.0);
        a.saveTo(file); before = songState(file);
        a.pressRecord(); expect(waitFor([&] { return a.recording(); }));
        a.waitForPosition(0.3);
        const int count = tracks.getTrackCount();
        a.timeline().setScrollY(0);
        expect(drop(a, { one }, 0.0, a.timeline().getHeight() - 40));
        a.waitForPosition(a.pos() + 0.4); a.pressStop(); expect(waitFor([&] { return ! a.recording(); })); settle();
        expect(tracks.getTrackCount() >= count); expectGapless(fileOf(mainClip(rec)));
        a.saveTo(file); const auto after = songState(file);
        int steps = 0;
        while (a.undo().canUndo() && steps < 2) { a.pressUndo(); settle(); ++steps; }
        a.saveTo(file); expectEquals(firstDifference(before, songState(file)), juce::String(), "two undo steps");
        for (int i = 0; i < steps; ++i) { a.pressRedo(); settle(); }
        a.saveTo(file); expectEquals(firstDifference(after, songState(file)), juce::String(), "redo");
    }

    // ── プラグイン (内蔵エフェクトで代表させる) ──
    static MasterPanel& master(App& a) { return FLOW_GET(a.mc, masterPanel); }
    static PluginChain& chain(App& a, int t) { return t < 0 ? a.engine().getMasterChain() : a.tracks().getTrack(t)->getPluginChain(); }
    static TrackHeaderView* header(App& a, int t)
    {
        for (auto* h : allParts<TrackHeaderView>(a.headers())) if (&h->getTrack() == a.tracks().getTrack(t)) return h;
        return nullptr;
    }
    static juce::OwnedArray<juce::TextButton>& chips(App& a, int t)
    {
        InsertRack& rack = t < 0 ? static_cast<InsertRack&>(master(a)) : *header(a, t);
        return rack.*access(peek::ChipsTag{});
    }
    static void put(App& a, int t, int slot, const char* id, float value)
    {
        auto p = BuiltInFactory::create(id);
        dynamic_cast<BuiltInEffect*>(p.get())->setP(0, value);
        chain(a, t).insertPluginAt(slot, std::move(p));
    }
    // 枠の中身: 名前:つまみの値 (音を通していないものは ! を付ける)
    static juce::String slots(App& a, int t)
    {
        juce::StringArray v;
        auto& c = chain(a, t);
        for (int i = 0; i < 8; ++i)
            if (auto* p = dynamic_cast<BuiltInEffect*>(c.getPlugin(i)))
                v.add(juce::String(i) + "=" + p->getPluginDescription().fileOrIdentifier.fromLastOccurrenceOf(".", false, false)
                      + ":" + juce::String(p->getP(0), 2) + (c.isBypassed(i) ? "!" : ""));
            else if (c.getMissingPlugin(i) != nullptr) v.add(juce::String(i) + "=missing");
        return v.joinIntoString(" ");
    }
    // 枠のドラッグの中身 (TrackHeaderView / MasterPanel の mouseDrag が作るもの)。JUCE のドラッグは本物の
    // マウスが押されている時しか始まらないため、同じ中身を作って渡す。空の枠はつかめない
    static juce::var grab(App& a, int t, int slot)
    {
        if (chain(a, t).getPlugin(slot) == nullptr) return {};
        auto* o = new juce::DynamicObject();
        o->setProperty("kind", "plugin"); o->setProperty("trackIdx", t); o->setProperty("slotIdx", slot);
        return juce::var(o);
    }
    static void release(App& a, const juce::var& what, int t, juce::Point<int> at, bool copy)
    {
        juce::DragAndDropTarget& target = t < 0 ? (juce::DragAndDropTarget&) master(a) : (juce::DragAndDropTarget&) *header(a, t);
        const Details d(what, &a.mc, at);
        if (! target.isInterestedInDragSource(d)) return;
        target.itemDragEnter(d); target.itemDragMove(d);
        const juce::ScopedValueSetter<juce::ModifierKeys> keys(juce::ModifierKeys::currentModifiers,
            juce::ModifierKeys(copy ? juce::ModifierKeys::altModifier : juce::ModifierKeys::noModifiers));
        target.itemDropped(d);
    }
    static bool move(App& a, int t, int slot, int toTrack, int toSlot, bool copy = false)
    {
        const auto what = grab(a, t, slot);
        if (what.getDynamicObject() == nullptr) return false;
        auto* chip = chips(a, toTrack)[toSlot];
        juce::Component& owner = toTrack < 0 ? (juce::Component&) master(a) : (juce::Component&) *header(a, toTrack);
        if (chip == nullptr) return false;
        release(a, what, toTrack, owner.getLocalPoint(chip, chip->getLocalBounds().getCentre()), copy);
        settle();
        return true;
    }
    void showSlots(App& a)
    {
        for (int i = 0; i < a.tracks().getTrackCount(); ++i)
        {
            a.tracks().getTrack(i)->setInsertSlotsVisible(true);
            a.tracks().getTrack(i)->setCustomHeight(Track::maxHeight);
        }
        a.headers().refresh(); a.headers().resized(); master(a).setCollapsed(false); master(a).setInsertSlotsVisible(true); a.mc.resized();
        settle();
    }

    void testPlugins()
    {
        const auto file = projectPath("Plugins");
        App a; create(a, file); a.mc.setSize(1600, 1000);
        a.addTrack(); a.addTrack();
        put(a, 0, 0, "utawave.eq", 20.0f); put(a, 0, 1, "utawave.comp", -20.0f); put(a, 1, 2, "utawave.reverb", 30.0f); put(a, -1, 0, "utawave.maximizer", 3.0f);
        showSlots(a);
        beginTest("track and master inserts share the same empty slot numbering");
        for (int t : { 0, -1 })
        {
            expect(chips(a, t)[0]->getComponentID().isEmpty());
            for (int i = 2; i < chips(a, t).size(); ++i)
            {
                expect(chips(a, t)[i]->isVisible());
                expectEquals(chips(a, t)[i]->getComponentID(), juce::String(i + 1).paddedLeft('0', 2));
            }
        }
        const auto snapshot = [&](int index, const juce::String& name)
        {
            const auto dir = juce::SystemStats::getEnvironmentVariable("UTAWAVE_INSERT_IMAGE", {});
            if (dir.isEmpty()) return;
            auto* h = header(a, index);
            juce::FileOutputStream out(juce::File(dir).getChildFile(name + ".png"));
            expect(out.openedOk() && out.setPosition(0) && out.truncate().wasOk()
                   && juce::PNGImageFormat().writeImageToStream(h->createComponentSnapshot(h->getLocalBounds(), true, 2.0f), out));
        };
        snapshot(0, "track");
        const auto all = [&] { return slots(a, 0) + " | " + slots(a, 1) + " | " + slots(a, -1); };
        const auto start = all();
        const auto step = [&](const char* what, const juce::String& want, std::function<bool()> act)
        {
            const auto before = all();
            expect(act(), juce::String(what) + ": could not drag");
            expectEquals(all(), want, what); expect(a.dirty(), juce::String(what) + ": unsaved");
            a.pressUndo(); settle(); expectEquals(all(), before, juce::String("undo: ") + what);
            a.pressRedo(); settle(); expectEquals(all(), want, juce::String("redo: ") + what);
            a.pressUndo(); settle();
        };
        const auto eq = slots(a, 0).upToFirstOccurrenceOf(" ", false, false).substring(2), comp = slots(a, 0).fromFirstOccurrenceOf(" ", false, false).substring(2),
                   rev = slots(a, 1).substring(2), maxi = slots(a, -1).substring(2);

        beginTest("plugins: swap, move and copy");
        step("swap in a track", "0=" + comp + " 1=" + eq + " | 2=" + rev + " | 0=" + maxi, [&] { return move(a, 0, 0, 0, 1); });
        step("to an empty slot", "1=" + comp + " 5=" + eq + " | 2=" + rev + " | 0=" + maxi, [&] { return move(a, 0, 0, 0, 5); });
        step("to another track", "1=" + comp + " | 0=" + eq + " 2=" + rev + " | 0=" + maxi, [&] { return move(a, 0, 0, 1, 0); });
        step("onto one in another track", "1=" + comp + " | 2=" + eq + " | 0=" + maxi, [&] { return move(a, 0, 0, 1, 2); });
        step("to the master", "1=" + comp + " | 2=" + rev + " | 0=" + maxi + " 3=" + eq, [&] { return move(a, 0, 0, -1, 3); });
        step("from the master", "0=" + eq + " 1=" + comp + " 4=" + maxi + " | 2=" + rev + " | ", [&] { return move(a, -1, 0, 0, 4); });
        step("swap in the master", "0=" + eq + " 1=" + comp + " | 2=" + rev + " | 2=" + maxi, [&] { return move(a, -1, 0, -1, 2); });
        step("copy in a track", "0=" + eq + " 1=" + comp + " 3=" + eq + " | 2=" + rev + " | 0=" + maxi, [&] { return move(a, 0, 0, 0, 3, true); });
        step("copy to another track", "0=" + eq + " 1=" + comp + " | 2=" + comp + " | 0=" + maxi, [&] { return move(a, 0, 1, 1, 2, true); });
        step("copy to the master", "0=" + eq + " 1=" + comp + " | 2=" + rev + " | 0=" + maxi + " 1=" + rev, [&] { return move(a, 1, 2, -1, 1, true); });
        step("copy in the master", "0=" + eq + " 1=" + comp + " | 2=" + rev + " | 0=" + maxi + " 5=" + maxi, [&] { return move(a, -1, 0, -1, 5, true); });
        expectEquals(all(), start);

        beginTest("plugins: a copy is separate, and keeps being switched off");
        chain(a, 0).setBypassed(0, true);
        expect(move(a, 0, 0, 1, 4, true)); expectEquals(slots(a, 1), "2=" + rev + " 4=" + eq + "!");
        dynamic_cast<BuiltInEffect*>(chain(a, 1).getPlugin(4))->setP(0, 111.0f);
        expectEquals(slots(a, 0).upToFirstOccurrenceOf(" ", false, false), "0=" + eq + "!", "the first one is not changed");
        a.pressUndo(); settle();
        expect(move(a, 0, 0, 1, 4)); expectEquals(slots(a, 1), "2=" + rev + " 4=" + eq + "!", "moved: still off"); a.pressUndo(); settle();
        expectEquals(slots(a, 0).upToFirstOccurrenceOf(" ", false, false), "0=" + eq + "!"); chain(a, 0).setBypassed(0, false);

        beginTest("plugins: nothing happens on the same slot, outside the slots, or from an empty slot");
        expect(move(a, 0, 0, 0, 0)); expectEquals(all(), start);
        release(a, grab(a, 0, 0), 0, { 20, 20 }, false); expectEquals(all(), start, "on the controls");
        release(a, grab(a, 0, 0), -1, { 1, 1 }, false); expectEquals(all(), start, "outside the slots of the master");
        // 見えていない枠には落とせない (低くしたトラック)
        a.tracks().getTrack(1)->setCustomHeight(60); a.headers().resized(); settle();
        auto* low = header(a, 1);
        expect(chips(a, 1)[1]->isVisible() && ! chips(a, 1)[2]->isVisible());
        snapshot(1, "short");
        release(a, grab(a, 0, 0), 1, { TrackHeaderView::controlsWidth + 40, low->getHeight() - 2 }, false); settle();
        for (int i = 3; i < 8; ++i) expect(chain(a, 1).getPlugin(i) == nullptr, "not into a hidden slot");
        while (all() != start && a.undo().canUndo()) { a.pressUndo(); settle(); }
        expectEquals(all(), start); showSlots(a);

        beginTest("plugins: an open window closes when its plugin moves away");
        a.headers().onPluginEditRequest(0, 0); settle();
        expect(findInWindows<EffectEditor>() != nullptr || findInWindows<juce::AudioProcessorEditor>() != nullptr, "opened");
        expect(move(a, 0, 0, 1, 0));
        expect(findInWindows<juce::AudioProcessorEditor>() == nullptr, "closed"); a.pressUndo(); settle(); expectEquals(all(), start);

        beginTest("plugins: the settings of one that could not be loaded come back with undo");
        juce::XmlElement lost("Plugin"); lost.setAttribute("name", "Lost"); lost.setAttribute("id", "VST3-Lost-1234-5678"); lost.setAttribute("slotIndex", 6);
        chain(a, 1).setMissingPlugin(6, lost); settle();
        const auto withLost = all();
        expect(move(a, 0, 0, 1, 6)); expectEquals(slots(a, 1), "2=" + rev + " 6=" + eq); a.pressUndo(); settle(); expectEquals(all(), withLost, "moved onto it");
        expect(move(a, 0, 0, 1, 6, true)); a.pressUndo(); settle(); expectEquals(all(), withLost, "copied onto it");
        expect(move(a, 1, 2, 1, 6)); expectEquals(slots(a, 1), "2=missing 6=" + rev, "swapped with it"); a.pressUndo(); settle(); expectEquals(all(), withLost);

        beginTest("plugins: what was arranged is saved");
        expect(move(a, 0, 0, -1, 4)); expect(move(a, -1, 0, 1, 1)); const auto arranged = all();
        a.saveTo(file);
        answering({ { u8"読み込めなかったプラグイン", "OK" } }, [&] { expect(a.mc.openExistingProject(file)); }); settle(); expectEquals(all(), arranged);
    }

    // でたらめに動かし続けても、全部元に戻せて、全部やり直せる
    void testRandomPlugins()
    {
        const auto range = juce::SystemStats::getEnvironmentVariable("UTAWAVE_DROP_SEEDS", "1,4");
        const int first = range.upToFirstOccurrenceOf(",", false, false).getIntValue(), count = range.fromFirstOccurrenceOf(",", false, false).getIntValue();
        for (int seed = first; seed < first + count; ++seed)
        {
            beginTest("plugins at random: seed " + juce::String(seed));
            juce::Random r(seed);
            const auto file = projectPath("Random" + juce::String(seed));
            App a; create(a, file); a.mc.setSize(1600, 1000); a.addTrack(); a.addTrack();
            const char* ids[] = { "utawave.eq", "utawave.comp", "utawave.reverb", "utawave.delay", "utawave.gate" };
            for (int t = -1; t < 2; ++t)
                for (int i = 0; i < 3; ++i) put(a, t, i * 2, ids[r.nextInt(5)], (float) (1 + r.nextInt(20)));
            showSlots(a);
            const auto all = [&] { return slots(a, 0) + " | " + slots(a, 1) + " | " + slots(a, -1); };
            a.undo().clearUndoHistory();
            juce::StringArray history { all() };
            for (int i = 0; i < 14; ++i)
            {
                const int t = r.nextInt(3) - 1, to = r.nextInt(3) - 1;
                const auto steps = a.undo().getUndoDescriptions().size();
                int slot = 0;
                for (int tries = 0; tries < 40 && chain(a, t).getPlugin(slot = r.nextInt(t < 0 ? 6 : 8)) == nullptr; ++tries) {}
                move(a, t, slot, to, r.nextInt(to < 0 ? 6 : 8), r.nextInt(3) == 0);
                if (r.nextInt(4) == 0) { a.pressPlay(); pump(30); a.pressStop(); }   // 鳴らしながらでも落ちない
                if (a.undo().getUndoDescriptions().size() != steps) history.add(all());
                else expectEquals(all(), history[history.size() - 1], "changed without an undo step");
            }
            expect(history.size() > 4, "something moved");
            const auto last = all();
            for (int i = history.size() - 1; --i >= 0;)
            {
                a.pressUndo(); settle(2);
                if (all() != history[i]) { expectEquals(all(), history[i], "undo " + juce::String(i)); break; }
            }
            expectEquals(all(), history[0]);
            while (a.undo().canRedo()) { a.pressRedo(); settle(2); }
            expectEquals(all(), last, "redo all");
        }
    }
};
static const auto dragDropTests = DragDropTests::all();
