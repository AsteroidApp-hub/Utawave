// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 曲を開いた後に 1 つずつ読み込まれるプラグインのテスト。本物のプラグインの代わりに、名前どおりにふるまう
// 部品を一覧へ登録して使う。読み込みの途中で保存・別の曲を開く・複製・削除をしても、設定が抜けないこと。

#include "FlowCommon.h"
#include "../../Source/UI/ProgressJob.h"
#include "../../Source/UI/StatusBar.h"
#include "../../Source/VST/PluginChain.h"
#include "../../Source/VST/PluginManager.h"

namespace peek
{
    FLOW_EXPOSE(pluginManager,                PluginManager MainComponent::*)
    FLOW_EXPOSE(pendingPluginRestores,        std::vector<ProjectManager::DeferredPlugin> MainComponent::*)
    FLOW_EXPOSE(chainRestoreQuiet,            int MainComponent::*)
    FLOW_EXPOSE(handlePluginDropAcrossTracks, void (MainComponent::*)(int, int, int, int, bool))
    FLOW_EXPOSE(deleteTracks,                 void (MainComponent::*)(const std::vector<int>&))
    struct dialogTextTag { using type = juce::String juce::AlertWindow::*; friend type access(dialogTextTag); };
    template struct Expose<dialogTextTag, &juce::AlertWindow::text>;
    FLOW_EXPOSE(duplicateTrack,               void (MainComponent::*)(int, bool))
}

namespace
{
// 名前の頭で決まるふるまい:
//   Null… = 作れない / Throw… = 作る途中で例外 / State… = 設定を戻す途中で例外 / その他 = 普通に動く
// broken に名前を入れておくと、その間だけ作れない。whileCreating は作っている最中に呼ばれる
struct Fakes
{
    juce::StringArray broken, made;
    // ここに名前がある間は、音の処理 / 準備 / 設定の取り出しで例外を投げる (音の処理は再生の途中からも変えられる)
    std::atomic<bool> processThrows { false };
    juce::StringArray prepareThrows, saveThrows;
    std::atomic<int> preparedElsewhere { 0 };   // 画面のスレッド以外で準備された回数 (VST3 の決まりでは 0 のはず)
    std::function<void(const juce::String&)> whileCreating;
    int alive { 0 };
    static Fakes& get() { static Fakes f; return f; }
    void reset() { broken.clear(); made.clear(); prepareThrows.clear(); saveThrows.clear(); processThrows = false; preparedElsewhere = 0; whileCreating = {}; alive = 0; }
};

struct FakePlugin : juce::AudioPluginInstance
{
    FakePlugin(const juce::PluginDescription& d)
        : AudioPluginInstance(BusesProperties().withInput("in", juce::AudioChannelSet::stereo()).withOutput("out", juce::AudioChannelSet::stereo())), desc(d)
    { ++Fakes::get().alive; }
    ~FakePlugin() override { --Fakes::get().alive; }
    void fillInPluginDescription(juce::PluginDescription& d) const override { d = desc; }
    const juce::String getName() const override { return desc.name; }
    void prepareToPlay(double, int) override
    {
        if (! juce::MessageManager::existsAndIsCurrentThread()) ++Fakes::get().preparedElsewhere;
        const juce::MessageManagerLock screen;   // 本物の VST3 と同じく、画面のスレッドが空くのを待つ
        if (Fakes::get().prepareThrows.contains(desc.name)) throw std::runtime_error("cannot prepare");
    }
    void releaseResources() override {}
    void processBlock(juce::AudioBuffer<float>& b, juce::MidiBuffer&) override
    {
        if (! desc.name.startsWith("Loud")) return;
        if (Fakes::get().processThrows) throw std::runtime_error("cannot process");
        b.applyGain(0.5f);
    }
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
    void getStateInformation(juce::MemoryBlock& m) override { if (Fakes::get().saveThrows.contains(desc.name)) throw std::runtime_error("cannot save"); m.replaceAll(state.toRawUTF8(), state.getNumBytesAsUTF8()); }
    void setStateInformation(const void* p, int n) override
    {
        if (desc.name.startsWith("State")) throw std::runtime_error("bad state");
        state = juce::String::fromUTF8((const char*) p, n);
    }
    juce::PluginDescription desc;
    juce::String state;
};

struct FakeFormat : juce::AudioPluginFormat
{
    juce::String getName() const override { return "Flow"; }
    void findAllTypesForFile(juce::OwnedArray<juce::PluginDescription>&, const juce::String&) override {}
    bool fileMightContainThisPluginType(const juce::String&) override { return true; }
    juce::String getNameOfPluginFromIdentifier(const juce::String& s) override { return s; }
    bool pluginNeedsRescanning(const juce::PluginDescription&) override { return false; }
    bool doesPluginStillExist(const juce::PluginDescription&) override { return true; }
    bool canScanForPlugins() const override { return false; }
    bool isTrivialToScan() const override { return true; }
    juce::StringArray searchPathsForPlugins(const juce::FileSearchPath&, bool, bool) override { return {}; }
    juce::FileSearchPath getDefaultLocationsToSearch() override { return {}; }
    bool requiresUnblockedMessageThreadDuringCreation(const juce::PluginDescription&) const override { return false; }
    void createPluginInstance(const juce::PluginDescription& d, double, int, PluginCreationCallback done) override
    {
        auto& f = Fakes::get();
        f.made.add(d.name);
        if (const auto act = f.whileCreating) act(d.name);   // 中で差し替えられてもよいように写してから
        if (d.name.startsWith("Throw")) throw std::runtime_error("cannot start");
        if (d.name.startsWith("Null") || f.broken.contains(d.name)) { done(nullptr, "not authorised"); return; }
        done(std::make_unique<FakePlugin>(d), {});
    }
};
}

class PluginLoadTests : public FlowTest
{
public:
    PluginLoadTests(const char* name, void (PluginLoadTests::*what)()) : FlowTest(name), run(what) {}
    void runTest() override { Fakes::get().reset(); (this->*run)(); Fakes::get().whileCreating = {}; expectEquals(Fakes::get().alive, 0, "all of them are gone"); }

    static std::vector<std::unique_ptr<PluginLoadTests>> all()
    {
        std::vector<std::unique_ptr<PluginLoadTests>> v;
        v.push_back(std::make_unique<PluginLoadTests>("plugins loaded after opening", &PluginLoadTests::testLoading));
        v.push_back(std::make_unique<PluginLoadTests>("plugins that do not load", &PluginLoadTests::testBroken));
        v.push_back(std::make_unique<PluginLoadTests>("plugins with bugs", &PluginLoadTests::testTroubles));
        v.push_back(std::make_unique<PluginLoadTests>("plugins loading at random", &PluginLoadTests::testRandom));
        v.push_back(std::make_unique<PluginLoadTests>("scanning plugins", &PluginLoadTests::testScanning));
        v.push_back(std::make_unique<PluginLoadTests>("checking plugins for ARA", &PluginLoadTests::testAraRecheck));
        return v;
    }

private:
    void (PluginLoadTests::*run)();
    static constexpr const char* kNotice = u8"読み込めなかったプラグイン";

    static juce::PluginDescription describe(const juce::String& name)
    {
        juce::PluginDescription d;
        d.name = name; d.pluginFormatName = "Flow"; d.manufacturerName = "Test"; d.fileOrIdentifier = "flow:" + name; d.uniqueId = name.hashCode();
        return d;
    }
    // 一覧にある = インストールされている
    static void install(App& a, std::initializer_list<const char*> names)
    {
        auto& pm = FLOW_GET(a.mc, pluginManager);
        bool there = false;
        for (auto* f : pm.getFormatManager().getFormats()) there = there || f->getName() == "Flow";
        if (! there) pm.getFormatManager().addFormat(std::make_unique<FakeFormat>());
        for (auto* n : names) pm.getKnownPluginListRW().addType(describe(n));
    }
    static PluginChain& chain(App& a, int t) { return t < 0 ? a.engine().getMasterChain() : a.tracks().getTrack(t)->getPluginChain(); }
    static void put(App& a, int t, int slot, const char* name, const juce::String& state, bool off = false)
    {
        auto p = std::make_unique<FakePlugin>(describe(name)); p->state = state;
        chain(a, t).insertPluginAt(slot, std::move(p)); if (off) chain(a, t).setBypassed(slot, true);
    }
    static size_t waiting(App& a) { return FLOW_GET(a.mc, pendingPluginRestores).size(); }
    // 今挿さっているもの: 位置=名前:設定 (音を通していないものは !、読み込めず預かっているものは ?)
    static juce::String now(App& a)
    {
        juce::StringArray all;
        for (int t = -1; t < a.tracks().getTrackCount(); ++t)
        {
            juce::StringArray v; auto& c = chain(a, t);
            for (int i = 0; i < 12; ++i)
                if (auto* p = dynamic_cast<FakePlugin*>(c.getPlugin(i))) v.add(juce::String(i) + "=" + p->getName() + ":" + p->state + (c.isBypassed(i) ? "!" : ""));
                else if (auto* x = c.getMissingPlugin(i)) v.add(juce::String(i) + "=" + saved(*x) + "?");
            all.add(v.joinIntoString(" "));
        }
        return all.joinIntoString(" | ");
    }
    static juce::String saved(const juce::XmlElement& e)
    {
        juce::MemoryBlock m; m.fromBase64Encoding(e.getStringAttribute("state"));
        return e.getStringAttribute("name") + ":" + m.toString() + (e.getBoolAttribute("bypassed") ? "!" : "");
    }
    // 保存したファイルに入っているもの (書式は now と同じ。順番は位置の順)
    static juce::String inFile(const juce::File& f)
    {
        auto xml = juce::parseXML(f); if (xml == nullptr) return "unreadable";
        juce::StringArray all { juce::String() };
        std::function<void(const juce::XmlElement&, int)> walk = [&](const juce::XmlElement& e, int where)
        {
            for (auto* c : e.getChildIterator())
            {
                int w = where;
                if (c->hasTagName("Track")) { all.add({}); w = all.size() - 1; }
                if (c->hasTagName("Plugins"))
                {
                    std::map<int, juce::String> v;
                    for (auto* p : c->getChildIterator()) v[p->getIntAttribute("slotIndex")] = saved(*p);
                    juce::StringArray s; for (auto& [slot, text] : v) s.add(juce::String(slot) + "=" + text);
                    all.set(w, s.joinIntoString(" "));
                }
                else walk(*c, w);
            }
        };
        walk(*xml, 0);
        return all.joinIntoString(" | ");
    }
    bool loaded(App& a) { const bool ok = waitFor([&] { return waiting(a) == 0; }, 20000); settle(); return ok; }

    void testLoading()
    {
        const auto file = projectPath("Song"), other = projectPath("Other");
        juce::String song, second;
        {
            App a; create(a, file); a.addTrack(); a.addTrack(); a.addTrack();
            put(a, -1, 1, "Glue", "m1"); put(a, 0, 0, "Alpha", "one"); put(a, 0, 3, "Beta", "two", true); put(a, 0, 4, "Alpha", ""); put(a, 2, 7, "Gamma", jp(u8"設定"));
            song = now(a); a.saveTo(file);
            create(a, other); a.addTrack(); put(a, -1, 0, "Alpha", "other master"); put(a, 0, 0, "Beta", "other");
            second = now(a); a.saveTo(other);
        }
        expectEquals(inFile(file), song);

        const auto open = [&](App& a, const juce::File& f) { install(a, { "Alpha", "Beta", "Gamma", "Glue" }); expect(a.mc.openExistingProject(f)); };

        beginTest("plugins come in one by one after the song is shown");
        {
            App a; Fakes::get().made.clear(); open(a, file);
            expectEquals((int) waiting(a), 5, "the song is there first"); expect(Fakes::get().made.isEmpty() && a.tracks().getTrackCount() == 3);
            expect(loaded(a)); expectEquals(now(a), song); expectEquals(Fakes::get().made.size(), 5, "each once");
            expect(! a.dirty(), "opening is not a change"); expectEquals(FLOW_GET(a.mc, chainRestoreQuiet), 0);
            a.headers().onTrackChanged(); expect(a.dirty(), "later changes count again");
        }

        beginTest("plugins: saving, exporting and other steps right after opening keep every one of them");
        struct Step { const char* name; std::function<void(App&)> act; };
        const auto copy = projectPath("Copy");
        for (auto& s : { Step { "save", [&](App& a) { a.saveTo(copy); expectEquals(inFile(copy), song); } },
                         Step { "autosave", [&](App& a) { a.headers().onTrackChanged(); a.autoSave(); expectEquals(inFile(file), song); } },
                         Step { "delete and undo", [&](App& a) { FLOW_GET(a.mc, deleteTracks)({ 0 }); a.pressUndo(); } },
                         Step { "swap and undo", [&](App& a) { FLOW_GET(a.mc, handlePluginDropAcrossTracks)(0, 0, 2, 7, false); a.pressUndo(); } },
                         Step { "duplicate and undo", [&](App& a) { FLOW_GET(a.mc, duplicateTrack)(0, false);
                                    expectEquals(now(a), song.replaceFirstOccurrenceOf(" |  | ", " | 0=Alpha:one 3=Beta:two! 4=Alpha: |  | ")); a.pressUndo(); } } })
            for (int wait : { 0, 1, 3 })   // 1 つも / 1 つ / 3 つ入ったところで
            {
                App a; open(a, file); expect(waitFor([&] { return (int) waiting(a) <= 5 - wait; }));
                s.act(a); expect(loaded(a)); settle();
                expectEquals(now(a), song, juce::String(s.name) + " after " + juce::String(wait));
                a.saveTo(file); expectEquals(inFile(file), song, s.name);
            }

        beginTest("plugins: another song opened, or the app closed, before all are in");
        for (int wait : { 0, 2 })
        {
            App a; open(a, file); expect(waitFor([&] { return (int) waiting(a) <= 5 - wait; }));
            open(a, other); expect(loaded(a)); pump(200); expectEquals(now(a), second, "nothing of the first song");
            open(a, file); expect(waitFor([&] { return (int) waiting(a) <= 5 - wait; }));
            create(a, projectPath("Fresh" + juce::String(wait))); pump(200); expectEquals(now(a), juce::String(), "nothing in a new song");
            open(a, file); open(a, file); expect(loaded(a)); expectEquals(now(a), song, "opened twice in a row");
            open(a, file); expect(waitFor([&] { return (int) waiting(a) <= 5 - wait; }));
        }
        pump(200);

        // 認証の案内など、プラグインが作られている途中に自分の画面を出すと、その間もアプリは動き続ける
        beginTest("plugins: one that opens its own window while it starts");
        for (int at = 0; at < 5; ++at)
        {
            App a; open(a, file); int n = 0;
            const auto during = [&](std::function<void()> act)
            { n = 0; Fakes::get().whileCreating = [&, act](const juce::String&) { if (n++ == at) { Fakes::get().whileCreating = {}; pump(150); act(); pump(50); } }; };
            during([&] { a.saveTo(copy); });
            expect(loaded(a)); expectEquals(now(a), song); expectEquals(inFile(copy), song, "saved while plugin " + juce::String(at) + " starts");
            open(a, file); during([&] { FLOW_GET(a.mc, deleteTracks)({ 0 }); a.pressUndo(); });
            expect(loaded(a)); expectEquals(now(a).removeCharacters("?"), song, "a track deleted and brought back meanwhile"); a.saveTo(copy); expectEquals(inFile(copy), song);
            open(a, file); during([&] { open(a, other); });
            expect(loaded(a)); pump(100); expectEquals(now(a), second, "another song opened meanwhile");
            Fakes::get().whileCreating = {};
        }
    }

    void testBroken()
    {
        const auto file = projectPath("Broken"); juce::String song;
        {
            App a; create(a, file); a.addTrack(); a.addTrack();
            put(a, 0, 0, "Good", "g"); put(a, 0, 1, "Null", "n"); put(a, 0, 2, "Throw", "t", true); put(a, 0, 5, "State", "s"); put(a, 1, 0, "Gone", "x"); put(a, 1, 1, "Good", "g2"); put(a, -1, 0, "Later", "l");
            song = now(a); a.saveTo(file);
        }
        const juce::String kept = "0=Later:l? | 0=Good:g 1=Null:n? 2=Throw:t!? 5=State:s? | 0=Gone:x? 1=Good:g2";
        Fakes::get().broken.add("Later");
        const auto open = [&](App& a) { install(a, { "Good", "Null", "Throw", "State", "Later" }); expect(a.mc.openExistingProject(file)); };

        beginTest("plugins that fail or are not installed keep their settings, the others work");
        {
            App a;
            answering({ { kNotice, "OK", [&] { auto* w = dialogs != nullptr ? currentDialog() : nullptr; expect(w != nullptr); } } }, [&] { open(a); loaded(a); });
            expectEquals(now(a), kept); expect(! a.dirty());
            a.saveTo(file); expectEquals(inFile(file), song, "written back as they were");
        }

        beginTest("plugins: the notice comes once, also when saving hurries the rest");
        {
            App a;
            answering({ { kNotice, "OK" } }, [&] { open(a); a.saveTo(file); settle(); });
            expectEquals(now(a), kept); expectEquals(inFile(file), song); pump(200); expectNoDialog("no second notice");
        }

        beginTest("plugins: once they can be loaded again they come back with their settings");
        Fakes::get().broken.clear();
        {
            App a; answering({ { kNotice, "OK" } }, [&] { open(a); loaded(a); });
            expectEquals(now(a), kept.replace("Later:l?", "Later:l"));
        }

        beginTest("plugins: a copy that cannot be made is not lost silently");
        {
            App a; answering({ { kNotice, "OK" } }, [&] { open(a); loaded(a); });
            Fakes::get().broken.add("Good");
            FLOW_GET(a.mc, duplicateTrack)(1, false); settle();
            expectEquals(now(a), kept.replace("Later:l?", "Later:l") + " | 0=Gone:x? 1=Good:g2?", "a duplicated track keeps the settings");
            a.pressUndo(); settle(); const auto before = now(a);
            for (auto* name : { "Good", "Throw" })
            {
                put(a, 1, 4, name, "z");
                answering({ { u8"プラグインのコピーに失敗", "OK" } }, [&] { FLOW_GET(a.mc, handlePluginDropAcrossTracks)(1, 4, 0, 7, true); });
                chain(a, 1).removePlugin(4); settle();
            }
            expectEquals(now(a).trimEnd(), before.trimEnd());
        }
    }

    void testTroubles()
    {
        const char* title = u8"プラグインでエラーが起きました"; const auto file = projectPath("Buggy");
        const auto open = [&](App& a) { install(a, { "Alpha", "Loud" }); expect(a.mc.openExistingProject(file)); };
        const auto text = [&] { auto* w = currentDialog(); return w != nullptr ? w->*access(peek::dialogTextTag {}) : juce::String("no dialog"); };
        {
            App a; create(a, file); a.addTrack(); put(a, 0, 0, "Alpha", "first"); put(a, 0, 1, "Loud", "loud"); put(a, -1, 0, "Alpha", "m"); a.saveTo(file);
            const auto wav = file.getSiblingFile("Audio").getChildFile("tone.wav"); wav.getParentDirectory().createDirectory();
            juce::AudioBuffer<float> b(1, 48000 * 4); for (int i = 0; i < b.getNumSamples(); ++i) b.setSample(0, i, 0.25f);
            std::unique_ptr<juce::OutputStream> os = wav.createOutputStream(); juce::WavAudioFormat fmt;
            auto w = fmt.createWriterFor(os, juce::AudioFormatWriterOptions {}.withSampleRate(48000.0).withNumChannels(1).withBitsPerSample(24));
            expect(w != nullptr && w->writeFromAudioSampleBuffer(b, 0, b.getNumSamples())); w.reset();
            a.tracks().getTrack(0)->addClipToLane0(wav, 0.0, 4.0); a.saveTo(file);
        }

        beginTest("plugins with bugs: a project is saved even when a plugin throws, with the settings read last");
        {
            App a; open(a); expect(loaded(a)); Fakes::get().saveThrows.add("Alpha");
            answering({ { title, "OK", [&] { expect(text().contains("Alpha") && ! text().contains("Loud"), text()); } } }, [&] { a.saveTo(file); settle(); pump(200); });
            expectEquals(inFile(file), juce::String("0=Alpha:m | 0=Alpha:first 1=Loud:loud"));
            a.autoSave(); a.saveTo(file); pump(200); expectNoDialog("told once"); expect(! a.dirty());
            expectEquals(inFile(file), juce::String("0=Alpha:m | 0=Alpha:first 1=Loud:loud"));
            FLOW_GET(a.mc, duplicateTrack)(0, false); settle(); pump(150);
            Fakes::get().saveThrows.clear();
            expect(now(a).endsWith("| 0=Alpha:first 1=Loud:loud | 0=Alpha:first 1=Loud:loud"), now(a));
        }

        beginTest("plugins with bugs: one that throws while playing is stopped and told, the app goes on");
        {
            App a; open(a); expect(loaded(a)); a.pressPlay(); pump(150);
            Fakes::get().processThrows = true;
            answering({ { title, "OK", [&] { expect(text().contains("Loud") && ! text().contains("Alpha"), text()); } } },
                      [&] { expect(waitFor([&] { return chain(a, 0).isFailed(1); })); pump(300); });
            expect(a.playing(), "still playing"); expect(! a.dirty(), "not a change of the song"); expect(! chain(a, 0).isFailed(0));
            pump(200); a.pressStop(); a.saveTo(file); expectEquals(inFile(file), juce::String("0=Alpha:m | 0=Alpha:first 1=Loud:loud"), "nothing lost");
            Fakes::get().processThrows = false;
        }

        beginTest("plugins with bugs: one that throws during an export leaves its effect out, the rest is written");
        {
            App a; open(a); expect(loaded(a)); juce::AudioBuffer<float> with, without;
            const auto render = [&](juce::AudioBuffer<float>& out, bool breaks)
            { a.engine().renderOfflineRange(1.0, 2.0, out, [&](double done) { if (breaks && done > 0.5) Fakes::get().processThrows = true; }); };
            render(with, false); expectWithinAbsoluteError(with.getSample(0, 24000), 0.125f, 0.001f);
            answering({ { title, "OK", [&] { expect(text().contains("Loud"), text()); } } }, [&] { render(without, true); pump(200); });
            expectWithinAbsoluteError(without.getSample(0, 12000), 0.125f, 0.001f); expectWithinAbsoluteError(without.getSample(0, 40000), 0.25f, 0.001f); expectEquals(without.getNumSamples(), with.getNumSamples());
            Fakes::get().processThrows = false;
        }

        beginTest("plugins: an export can be cancelled with plugins in the song, and prepares them on the screen's thread");
        {
            App a; open(a); expect(loaded(a)); Fakes::get().preparedElsewhere = 0;
            for (int i = 0; i < 3; ++i)
            {
                juce::AudioBuffer<float> out; std::atomic<bool> started { false }; auto r = ProgressJob::Result::done;
                answering({ { "Exporting", "Cancel", [&] { waitFor([&] { return started.load(); }); } } }, [&]
                {
                    r = ProgressJob::run("Exporting", [&](ProgressJob& job)
                    { a.engine().renderOfflineRange(0.0, 600.0, out, [&](double p) { started = true; job.progress(p); }, {}, false, true, [&] { return job.cancelled(); }); return true; });
                });
                expect(r == ProgressJob::Result::cancelled);
                a.pressPlay(); pump(120); expect(a.playing(), "still works"); a.pressStop();
            }
            expectEquals(Fakes::get().preparedElsewhere.load(), 0, "prepared on another thread");
        }

        beginTest("plugins with bugs: one that throws while it is prepared does not stop the song from opening");
        {
            Fakes::get().prepareThrows.add("Loud");
            App a; answering({ { title, "OK" } }, [&] { open(a); expect(loaded(a)); pump(300); });
            expect(chain(a, 0).isFailed(1)); expect(! a.dirty()); expectEquals(now(a), juce::String("0=Alpha:m | 0=Alpha:first 1=Loud:loud"));
            Fakes::get().prepareThrows.clear();
        }
    }

    // ── スキャン (画面からの操作は SmallWindowTests の plugin manager) ──
    juce::File plugins() const { return root.getChildFile("Plug-ins"); }
    void files(std::initializer_list<const char*> names) const
    {
        plugins().deleteRecursively();
        for (auto* n : names) plugins().getChildFile(juce::String(n) + ".vst3").createDirectory();
    }
    static juce::String listed(const juce::KnownPluginList& l)
    {
        juce::StringArray v; for (auto& d : l.getTypes()) v.add(d.name + (d.hasARAExtension ? "*" : ""));
        v.sort(false); return v.joinIntoString(",");
    }
    static juce::String stored() { PluginManager m; m.load(); return listed(m.getKnownPluginList()); }

    // Windows では、落ちた子プロセスに気づくまで 1 つにつき 10 秒ほどかかる (JUCE の生存確認の間隔)
   #if JUCE_WINDOWS
    static constexpr int kScanMs = 150000;
   #else
    static constexpr int kScanMs = 30000;
   #endif

    void testScanning()
    {
        PluginManager pm; pm.initialise();
        pm.setSearchPathsForFormat("VST3", juce::FileSearchPath(plugins().getFullPathName()));   // この Mac の本物のプラグインは調べない
        auto& list = pm.getKnownPluginListRW(); list.clear();
        double last = -1.0; bool finished = false, backwards = false;
        const auto scan = [&]
        {
            last = -1.0; finished = backwards = false;
            pm.startScan([&](double p, juce::String) { backwards = backwards || p < last - 1.0e-9 || p > 1.0; last = p; }, [&] { finished = true; });
        };
        const auto complete = [&] { scan(); const bool ok = waitFor([&] { return finished; }, kScanMs); settle(); return ok && ! backwards; };

        beginTest("scan: every kind in one file, slow ones, broken replies and empty files");
        files({ "Good A", "Multi B", "Slow C", "Garbage D", "Nothing E" });
        plugins().getChildFile("sub/deeper/Good F.vst3").createDirectory(); plugins().getChildFile("Good G.txt").create();
        expect(complete()); expectEquals(listed(list), juce::String("Good A,Good F,Multi B 1,Multi B 2,Multi B 3,Slow C")); expectEquals(stored(), listed(list));
        expect(pm.getSkippedPluginNames().isEmpty(), "none of them is marked as broken");

        beginTest("scan: again without changes, after an update, and several that crash in a row");
        expect(complete()); expectEquals(list.getNumTypes(), 6, "nothing twice");
        files({ "Crash 1", "Crash 2", "Good A", "Crash 3", "Good Z" });
        expect(complete()); expect(listed(list).contains("Good Z") && listed(list).contains("Good A"));
        expectEquals(pm.getSkippedPluginNames().size(), 3); { PluginManager m; m.load(); expectEquals(m.getSkippedPluginNames().size(), 3, "remembered"); }
        expect(! PluginManager::getDeadMansPedalFile().existsAsFile() || PluginManager::getDeadMansPedalFile().loadFileAsString().trim().isEmpty(), "nothing left as unfinished");
        pm.prepareFullRescan(); expectEquals(listed(list), juce::String("Good A,Good Z"), "those that are gone leave the list");

        beginTest("scan: stopped, started again, and thrown away in the middle");
        files({ "Good A", "Hang B", "Good C" });
        for (int i = 0; i < 3; ++i)
        {
            const auto t = juce::Time::getMillisecondCounter();
            scan(); pump(120 * i); if (i == 1) scan(); pm.cancelScan();
            expect(juce::Time::getMillisecondCounter() - t < 8000, "stops without waiting for the plugin"); expect(! pm.isScanning());
        }
        expect(pm.getSkippedPluginNames().isEmpty(), "stopped by hand: not marked as broken");
        { PluginManager m; m.initialise(); m.startScan(); pump(200); }
        files({ "Good A", "Good C" }); expect(complete()); expect(listed(list).contains("Good C"), "a scan after stopping finds everything");

        // 本物の子プロセス: 中身の無いファイルでも落ちず、除外もしない
        beginTest("scan: with the scanner the app really uses");
        const auto real = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("UtawaveFlowRealScanner"); real.create();
        files({ "Good A", "Good C" });
        const auto binary = plugins().getChildFile("Good C.vst3/Contents/MacOS/Good C"); binary.create(); binary.replaceWithText("not a program");
        plugins().getChildFile("Good C.vst3/Contents/x86_64-win/Good C.vst3").create();
        list.clear(); expect(complete()); expectEquals(list.getNumTypes(), 0); expect(pm.getSkippedPluginNames().isEmpty());
        real.deleteFile();
    }

    // 以前の版で調べた一覧に、ARA 対応の印を裏で付け直す
    void testAraRecheck()
    {
        files({ "Good Ara A", "Good B", "Crash C", "Multi Ara D" });
        const auto fill = [&](PluginManager& pm, bool hang)
        {
            auto& l = pm.getKnownPluginListRW(); l.clear();
            const auto add = [&](const juce::String& file, const juce::String& name)
            {
                juce::PluginDescription d; d.name = name; d.pluginFormatName = "VST3"; d.uniqueId = name.hashCode();
                d.fileOrIdentifier = plugins().getChildFile(file + ".vst3").getFullPathName(); l.addType(d);
            };
            if (hang) add("Hang E", "Hang E");   // 後から加えたものほど先に調べられる = これは最後
            add("Good Ara A", "Good Ara A"); add("Good B", "Good B"); add("Crash C", "Crash C"); add("Gone Ara", "Gone Ara");
            for (int i = 1; i < 4; ++i) add("Multi Ara D", "Multi Ara D " + juce::String(i));
            pm.save();
        };
        const juce::String before = "Crash C,Gone Ara,Good Ara A,Good B,Multi Ara D 1,Multi Ara D 2,Multi Ara D 3",
                           after  = "Crash C,Gone Ara,Good Ara A*,Good B,Multi Ara D 1*,Multi Ara D 2*,Multi Ara D 3*";
        int found = -1; bool completed = false;
        const auto done = [&](int n, bool c) { found = n; completed = c; };
        {
            PluginManager pm; pm.initialise(); fill(pm, false); expectEquals(stored(), before);
            beginTest("ARA check: marks those that support it and changes nothing else");
            pm.startAraRecheck(done); expect(waitFor([&] { return found >= 0; }, kScanMs));
            expectEquals(found, 4); expect(completed); expectEquals(listed(pm.getKnownPluginList()), after); expectEquals(stored(), after);
            expect(pm.getSkippedPluginNames().isEmpty(), "one that crashes stays usable");

            beginTest("ARA check: stopped by a scan or by closing the app");
            files({ "Good Ara A", "Good B", "Crash C", "Multi Ara D", "Hang E" }); fill(pm, true); found = -1;
            pm.startAraRecheck(done); expect(waitFor([&] { return listed(pm.getKnownPluginList()).contains("A*"); }, kScanMs)); pump(300);
            pm.cancelScan(); settle(); expect(! completed, "to be continued at the next start"); expectEquals(found, 4); expect(! pm.isScanning());
        }
        for (bool hang : { false, true })
        {
            beginTest(juce::String("ARA check: once, a while after the app starts") + (hang ? " - closed in the middle" : ""));
            files({ "Good Ara A", "Good B", "Crash C", "Multi Ara D" }); if (hang) plugins().getChildFile("Hang E.vst3").createDirectory();
            { PluginManager pm; fill(pm, hang); }
            auto p = AppPreferences::load(); p.araRecheckDone = false; p.save();
            {
                App a; expect(waitFor([&] { return hang ? FLOW_GET(a.mc, pluginManager).isScanning() : AppPreferences::load().araRecheckDone; }, kScanMs));
                if (hang) pump(500);
                if (! hang) expectEquals(stored(), after);
            }
            expect(AppPreferences::load().araRecheckDone != hang, "done only when it went to the end");
        }
    }

    // どの順に何が起きても、開いた時の中身がそのまま残る
    void testRandom()
    {
        const auto range = juce::SystemStats::getEnvironmentVariable("UTAWAVE_PLUGIN_SEEDS", "1,4");
        const int first = range.upToFirstOccurrenceOf(",", false, false).getIntValue(), count = range.fromFirstOccurrenceOf(",", false, false).getIntValue();
        const char* names[] = { "Alpha", "Beta", "Gamma", "Null", "Throw", "State", "Gone" };
        for (int seed = first; seed < first + count; ++seed)
        {
            beginTest("plugins loading at random: seed " + juce::String(seed));
            juce::Random r(seed);
            const juce::File files[] = { projectPath("A" + juce::String(seed)), projectPath("B" + juce::String(seed)) };
            juce::String song[2];
            App a; install(a, { "Alpha", "Beta", "Gamma", "Null", "Throw", "State" });
            for (int f = 0; f < 2; ++f)
            {
                create(a, files[f]);
                for (int t = 0, n = 1 + r.nextInt(3); t < n; ++t) a.addTrack();
                for (int i = 0; i < 6; ++i) put(a, r.nextInt(a.tracks().getTrackCount() + 1) - 1, r.nextInt(8), names[r.nextInt(7)], juce::String(r.nextInt(1000)), r.nextInt(4) == 0);
                put(a, 0, 8, "Null", "always one notice");
                song[f] = now(a); a.saveTo(files[f]);
            }
            const auto copy = projectPath("C" + juce::String(seed));
            for (int round = 0; round < 6; ++round)
            {
                const int f = r.nextInt(2);
                const auto act = [&](int what)
                {
                    if (what == 0) { a.saveTo(copy); expectEquals(inFile(copy), song[f], "saved in the middle"); }
                    if (what == 1) { FLOW_GET(a.mc, deleteTracks)({ 0 }); a.pressUndo(); }
                    if (what == 2) { FLOW_GET(a.mc, duplicateTrack)(0, false); a.pressUndo(); }
                    if (what == 3) { a.seek(1.0); a.pressPlay(); pump(40); a.pressStop(); }
                };
                int left = 1 + r.nextInt(7); const int nested = r.nextInt(5), direct = r.nextInt(5), wait = r.nextInt(150);
                answering({ { kNotice, "OK" } }, [&]
                {
                    expect(a.mc.openExistingProject(files[f]));
                    Fakes::get().whileCreating = [&](const juce::String&) { if (--left == 0) { Fakes::get().whileCreating = {}; pump(20); act(nested); } };
                    pump(wait); act(direct); loaded(a);
                });
                Fakes::get().whileCreating = {};
                expectEquals(now(a).removeCharacters("?"), song[f], "round " + juce::String(round));
                a.saveTo(files[f]); expectEquals(inFile(files[f]), song[f]);
            }
        }
    }
};
static const auto pluginLoadTests = PluginLoadTests::all();
