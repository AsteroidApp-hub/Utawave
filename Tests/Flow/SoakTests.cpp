// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 長く使い続けるテスト。同じ操作を何度もくり返し、くり返すたびにメモリ・スレッド・開いたままのファイルが
// 増えていかないか、だんだん遅くならないかを調べる。
//   UTAWAVE_SOAK_ROUNDS=回数    1 つの操作をくり返す回数 (既定 12。前半は慣らしで、後半の増え方を見る)
//   UTAWAVE_SOAK_MINUTES=分     混ぜた操作をその時間だけ続ける (既定 0 = 短い確認だけ)
//   UTAWAVE_SOAK_ONLY=名前の一部
// メモリの数え方は Mac だけ (検査版の ASan / TSan では数えず、操作だけ行う)

#include "FlowCommon.h"
#include "../../Source/Audio/builtin/BuiltInFactory.h"
#include "../../Source/Edit/PluginActions.h"
#include "../../Source/UI/PianoRollEditor.h"
#if JUCE_MAC
 #include <malloc/malloc.h>
 #include <mach/mach.h>
 #include <libproc.h>
 #include <unistd.h>
extern "C" void* objc_autoreleasePoolPush(void);
extern "C" void  objc_autoreleasePoolPop(void*);
#endif
#if defined(__has_feature)
 #if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
  #define SOAK_CANNOT_COUNT 1
 #endif
#endif

namespace peek
{
    FLOW_EXPOSE(importAudioFilesAtDrop,  void (MainComponent::*)(const juce::Array<juce::File>&, double, int))
    FLOW_EXPOSE(openPianoRollFor,        void (MainComponent::*)(MidiClip*, Track*))
    FLOW_EXPOSE(makeChainResolver,       std::function<PluginChain*()> (MainComponent::*)(Track*))
    FLOW_EXPOSE(openPluginEditor,        void (MainComponent::*)(int, int))
    FLOW_EXPOSE(showPreferences,         void (MainComponent::*)())
    FLOW_EXPOSE(showExportDialog,        void (MainComponent::*)())
    FLOW_EXPOSE(showAudioSettings,       void (MainComponent::*)())
    FLOW_EXPOSE(showPluginManager,       void (MainComponent::*)())
    FLOW_EXPOSE(showAboutDialog,         void (MainComponent::*)())
    FLOW_EXPOSE(showShortcutsDialog,     void (MainComponent::*)())
    FLOW_EXPOSE(toggleLyricsWindow,      void (MainComponent::*)())
}

namespace
{

struct Usage
{
    double blocks { 0 }, bytes { 0 }, footprint { 0 };   // 使用中のメモリの個数と大きさ / OS から見た大きさ
    int threads { 0 }, files { 0 };
    std::array<int, 129> sizes {};                       // 16 バイトごとの個数 (最後は 2KB 以上)

    static constexpr bool counted()
    {
       #if JUCE_MAC && ! defined(SOAK_CANNOT_COUNT)
        return true;
       #else
        return false;
       #endif
    }
   #if JUCE_MAC
    // 使用中のメモリを 1 つずつ数える (malloc_zone_statistics の個数は実際とずれていくので使わない)
    static void countBlocks(Usage& u)
    {
        vm_address_t* zones = nullptr; unsigned count = 0;
        if (malloc_get_all_zones(mach_task_self(), nullptr, &zones, &count) != KERN_SUCCESS) return;
        for (unsigned i = 0; i < count; ++i)
        {
            auto* z = reinterpret_cast<malloc_zone_t*>(zones[i]);
            if (z == nullptr || z->introspect == nullptr || z->introspect->enumerator == nullptr) continue;
            const juce::String name(z->zone_name != nullptr ? z->zone_name : "");
            if (! name.contains("Malloc")) continue;   // Apple の部品が自分用に持つもの (caulk など) は、外から数えると落ちる
            z->introspect->force_lock(z);   // 数えている間は、ほかのスレッドも含めて確保・解放を止める
            z->introspect->enumerator(mach_task_self(), &u, MALLOC_PTR_IN_USE_RANGE_TYPE, zones[i], nullptr,
                [](task_t, void* context, unsigned, vm_range_t* ranges, unsigned n)
                {
                    auto& r = *static_cast<Usage*>(context);
                    for (unsigned k = 0; k < n; ++k) { ++r.blocks; r.bytes += (double) ranges[k].size; ++r.sizes[std::min<size_t>(ranges[k].size / 16, 128)]; }
                });
            z->introspect->force_unlock(z);
        }
    }
   #endif
    // before から増えた物の大きさごとの個数
    juce::String grownSince(const Usage& before, int rounds) const
    {
        juce::String t;
        for (size_t i = 0; i < sizes.size(); ++i)
            if (const int d = sizes[i] - before.sizes[i]; d > rounds / 2) t << " " << (int) i * 16 << "B x" << juce::String(d / (double) rounds, 1);
        return t;
    }
    static Usage now()
    {
        Usage u;
       #if JUCE_MAC
        countBlocks(u);
        task_vm_info_data_t vm {};
        mach_msg_type_number_t n = TASK_VM_INFO_COUNT;
        if (task_info(mach_task_self(), TASK_VM_INFO, (task_info_t) &vm, &n) == KERN_SUCCESS) u.footprint = (double) vm.phys_footprint;
        thread_act_array_t list {}; mach_msg_type_number_t count = 0;
        if (task_threads(mach_task_self(), &list, &count) == KERN_SUCCESS)
        {
            u.threads = (int) count;
            for (mach_msg_type_number_t i = 0; i < count; ++i) mach_port_deallocate(mach_task_self(), list[i]);
            vm_deallocate(mach_task_self(), (vm_address_t) list, count * sizeof(thread_act_t));
        }
        std::vector<proc_fdinfo> fds(4096);
        u.files = proc_pidinfo(getpid(), PROC_PIDLISTFDS, 0, fds.data(), (int) (fds.size() * sizeof(proc_fdinfo))) / (int) sizeof(proc_fdinfo);
       #endif
        return u;
    }
};

// アプリでは操作 1 回ごとに Mac が片付ける一時的な物を、テストでも同じように片付ける
struct TidyPool
{
   #if JUCE_MAC
    void* pool { objc_autoreleasePoolPush() };
    ~TidyPool() { objc_autoreleasePoolPop(pool); }
   #endif
};

double envNumber(const char* name, double fallback) { return juce::SystemStats::getEnvironmentVariable(name, juce::String(fallback)).getDoubleValue(); }

// 開いている窓を利用者と同じように閉じる (メイン画面は窓に入っていない)
void closeWindows()
{
    for (int guard = 0; guard < 20; ++guard)
    {
        juce::DocumentWindow* open = nullptr;
        for (int i = 0; i < juce::TopLevelWindow::getNumTopLevelWindows() && open == nullptr; ++i)
            if (auto* w = dynamic_cast<juce::DocumentWindow*>(juce::TopLevelWindow::getTopLevelWindow(i)); w != nullptr && w->isVisible()) open = w;
        if (open == nullptr) break;
        const juce::Component::SafePointer<juce::DocumentWindow> alive(open);
        open->closeButtonPressed();
        pump(10);
        if (alive != nullptr && alive->isCurrentlyModal()) { alive->exitModalState(0); pump(10); }
    }
    settle(2);
}

} // namespace

class SoakTests : public FlowTest
{
public:
    SoakTests() : FlowTest("using it for a long time") {}

    void runTest() override
    {
        only = juce::SystemStats::getEnvironmentVariable("UTAWAVE_SOAK_ONLY", {});
        const int rounds = juce::jmax(6, (int) envNumber("UTAWAVE_SOAK_ROUNDS", 12));
        const double minutes = envNumber("UTAWAVE_SOAK_MINUTES", 0.0);
        App a; app = &a;
        a.mc.setSize(1400, 900);
        build();
        makeActions();
        testWaveformFileDoesNotGrow();
        for (auto& act : actions) if (only.isEmpty() || act.name.containsIgnoreCase(only)) repeat(act, rounds);
        if (minutes > 0.0) mixed(minutes);
        closeWindows();
        app = nullptr;
    }

private:
    struct Action { juce::String name; std::function<void()> run; double allowedKb { 2.0 }; };
    App* app {};
    juce::String only;
    juce::File file, song, other;
    std::vector<Action> actions;
    enum { Vocal, Backing, Midi };

    Track* track(int i) { return app->tracks().getTrack(i); }

    // 声 (分割 3 つ + テイク) / 1 分のオケ / MIDI。声とオケに内蔵エフェクト
    void build()
    {
        beginTest("the song");
        file = projectPath("Soak");
        create(*app, file);
        const auto audio = file.getParentDirectory().getChildFile("Audio");
        writeTone(audio.getChildFile("vocal.wav"), 12.0, 330.0);
        writeTone(audio.getChildFile("backing.wav"), 60.0, 110.0);
        song = root.getChildFile("new song.wav"); writeTone(song, 5.0, 500.0);
        auto* v = app->addTrack();
        for (int i = 0; i < 3; ++i) v->addClipToLane0(audio.getChildFile("vocal.wav"), i * 4.0, 3.9)->setFileOffset(i * 4.0);
        v->ensureLane(1)->addClip(audio.getChildFile("vocal.wav"), 0.0, 6.0, v->getFormatManager(), v->getThumbnailCache());
        app->addTrack(true)->addClipToLane0(audio.getChildFile("backing.wav"), 0.0, 60.0);
        app->headers().onAddMidiTrack();
        auto* c = track(Midi)->addMidiClip(0.0, 8.0);
        for (int i = 0; i < 16; ++i)
        {
            c->getSequence().addEvent(juce::MidiMessage::noteOn(1, 60 + i % 12, 0.8f), i * 0.5);
            c->getSequence().addEvent(juce::MidiMessage::noteOff(1, 60 + i % 12), i * 0.5 + 0.45);
        }
        c->getSequence().updateMatchedPairs();
        v->getPluginChain().insertPluginAt(0, BuiltInFactory::create("utawave.eq"));
        v->getPluginChain().insertPluginAt(1, BuiltInFactory::create("utawave.comp"));
        track(Backing)->getPluginChain().insertPluginAt(0, BuiltInFactory::create("utawave.maximizer"));
        app->headers().refresh();
        app->saveTo(file);
        other = projectPath("Soak other");
        other.getParentDirectory().createDirectory();
        file.copyFileTo(other);
        audio.copyDirectoryTo(other.getSiblingFile("Audio"));
        app->undo().clearUndoHistory();
        waitForWaveforms();
        expectEquals(app->tracks().getTrackCount(), 3);
    }
    void waitForWaveforms()
    {
        waitFor([&]
        {
            bool ready = true;
            app->tracks().forEachAudioClip([&](AudioClip& c) { ready = c.getThumbnail().isFullyLoaded(); return ready; });
            return ready;
        }, 20000);
    }
    void picture() { app->mc.createComponentSnapshot(app->mc.getLocalBounds()); }
    void undoAll() { while (app->undo().canUndo()) app->pressUndo(); }
    juce::Point<int> at(double sec, int trackIndex, double part = 0.5)
    {
        auto& tv = app->timeline();
        const double pps = tv.getHorizontalZoom() * app->settings().initialBpm / 60.0;
        return { (int) (sec * pps - tv.getScrollX()),
                 tv.getRuler().getDesiredHeight() + app->tracks().getTrackY(trackIndex) - tv.getScrollY() + (int) (part * track(trackIndex)->getMainHeight()) };
    }

    void makeActions()
    {
        using MK = juce::ModifierKeys;
        auto& a = *app;
        auto window = [this](const char* name, std::function<void()> open)
        {
            actions.push_back({ juce::String("window: ") + name, [this, open, n = juce::String(name)]
            {
                const int before = juce::TopLevelWindow::getNumTopLevelWindows();
                open(); settle(2);
                expect(juce::TopLevelWindow::getNumTopLevelWindows() > before, n + " did not open");
                for (int i = 0; i < juce::TopLevelWindow::getNumTopLevelWindows(); ++i)
                    if (auto* w = juce::TopLevelWindow::getTopLevelWindow(i)) w->createComponentSnapshot(w->getLocalBounds());
                closeWindows();
                expectEquals(juce::TopLevelWindow::getNumTopLevelWindows(), before, n + " did not close");
            }, 6.0 });   // 窓 1 つにつき、macOS の画面部品が 1KB ほど控える
        };
        actions.push_back({ "nothing", [] { pump(100); } });
        actions.push_back({ "draw", [this] { app->mc.repaint(); picture(); } });
        actions.push_back({ "zoom and scroll", [this]
        {
            auto& tv = app->timeline();
            const double zoom = tv.getHorizontalZoom();
            for (double z : { 20.0, 80.0, 400.0, 3000.0, 60000.0 }) { tv.setHorizontalZoom(z); picture(); }
            tv.setHorizontalZoom(zoom); picture();
        } });
        actions.push_back({ "play and stop", [this] { app->seek(0.0); app->pressPlay(); pump(150); app->seek(5.0); pump(80); app->pressStop(); pump(40); } });
        actions.push_back({ "loop playback", [this]
        {
            FLOW_GET(app->mc, loopStartSecs) = 1.0; FLOW_GET(app->mc, loopEndSecs) = 1.2; FLOW_GET(app->mc, loopActive) = true;
            app->engine().setLoopRange(1.0, 1.2, true);
            app->seek(1.0); app->pressPlay(); pump(700); app->pressStop();
            FLOW_GET(app->mc, loopActive) = false; app->engine().setLoopRange(1.0, 1.2, false);
        } });
        actions.push_back({ "edit while playing", [this]
        {
            app->seek(0.0); app->pressPlay(); pump(50);
            const auto p = at(1.5, Vocal);
            clickAt(app->timeline(), p, MK::altModifier); pump(40);
            dragFromTo(app->timeline(), at(2.5, Vocal), at(2.5, Vocal) + juce::Point<int>(30, 0)); pump(40);
            app->pressStop(); undoAll();
        } });
        actions.push_back({ "split, move and undo", [this]
        {
            for (int i = 0; i < 4; ++i) clickAt(app->timeline(), at(0.5 + i * 0.7, Vocal), MK::altModifier);
            dragFromTo(app->timeline(), at(0.8, Vocal), at(0.8, Vocal) + juce::Point<int>(20, 0));
            app->press('A', MK::commandModifier); app->press('C', MK::commandModifier); app->press('V', MK::commandModifier);
            app->press(juce::KeyPress::deleteKey);
            picture(); undoAll();
        } });
        actions.push_back({ "record and undo", [this]
        {
            auto* t = track(Vocal);
            app->seek(14.0); app->arm(t); app->record(0.4); app->arm(t, false);
            waitForWaveforms(); picture(); undoAll();
        }, 12.0 });   // 録った音声の波形は、元に戻してもやり直せるように控えておく (上限あり)。以下も同じ
        actions.push_back({ "punch in, retake and undo", [this]
        {
            auto* t = track(Vocal);
            app->seek(1.0); app->arm(t); app->pressPlay(); pump(120); app->pressRecord(); pump(200);
            app->press('Q', 0, 'q'); pump(250); app->pressStop(); app->arm(t, false); pump(60);
            waitForWaveforms(); undoAll();
        }, 12.0 });
        actions.push_back({ "import and undo", [this]
        {
            FLOW_GET(app->mc, importAudioFilesAtDrop)({ song }, 1.0, app->tracks().getTrackCount());
            waitForWaveforms(); picture(); undoAll();
        }, 60.0 });
        actions.push_back({ "tracks and effects", [this]
        {
            auto* t = app->addTrack();
            for (int i = 0; i < 6; ++i)
            {
                static const char* ids[] { "utawave.eq", "utawave.comp", "utawave.deesser", "utawave.gate", "utawave.delay", "utawave.reverb" };
                app->undo().beginNewTransaction();
                app->undo().perform(new EditActions::PluginSlotAction(FLOW_GET(app->mc, makeChainResolver)(t), i, BuiltInFactory::create(ids[i]), [] {}, [](juce::AudioPluginInstance*) {}));
            }
            app->headers().onTrackDuplicateRequest(app->tracks().indexOf(t), false);
            app->pressPlay(); pump(80); app->pressStop(); picture(); undoAll();
        }, 4.0 });   // 初めの数十回は、描画などの控えが少しずつ埋まる (150 回なら 1 KB ほどに落ち着く)
        actions.push_back({ "key change and stretch", [this]
        {
            app->timeline().applyClipStretch(track(Vocal), mainClip(track(Vocal)), 1.25, false, 2.0);
            settle(); waitForWaveforms(); undoAll();
        } });
        actions.push_back({ "save", [this] { app->saveTo(file); app->autoSave(); } });
        actions.push_back({ "open another song and come back", [this]
        {
            for (auto& f : { other, file }) { expect(app->mc.openExistingProject(f), "open"); settle(2); waitForWaveforms(); picture(); }
        } });
        actions.push_back({ "export", [this]
        {
            app->engine().preparePlayback(app->tracks());
            juce::AudioBuffer<float> b;
            app->engine().renderOfflineRange(0.0, 14.0, b, {}, {}, false, true);
            expectEquals(b.getNumSamples(), (int) (14.0 * kSr), "render");
        } });
        window("piano roll", [this] { FLOW_GET(app->mc, openPianoRollFor)(track(Midi)->getMidiClip(0), track(Midi)); });
        window("EQ",         [this] { FLOW_GET(app->mc, openPluginEditor)(Vocal, 0); pump(100); });
        window("compressor", [this] { FLOW_GET(app->mc, openPluginEditor)(Vocal, 1); pump(100); });
        window("preferences", [&a] { FLOW_GET(a.mc, showPreferences)(); });
        window("export",      [&a] { FLOW_GET(a.mc, showExportDialog)(); });
        window("audio settings", [&a] { FLOW_GET(a.mc, showAudioSettings)(); });
        window("plugin manager", [&a] { FLOW_GET(a.mc, showPluginManager)(); });
        window("about",       [&a] { FLOW_GET(a.mc, showAboutDialog)(); });
        window("shortcuts",   [&a] { FLOW_GET(a.mc, showShortcutsDialog)(); });
        window("lyrics",      [&a] { FLOW_GET(a.mc, toggleLyricsWindow)(); });
        actions.push_back({ "a second app window", [this]
        {
            auto* engine = FlowDevice::get().engine.load();
            App b;
            FlowDevice::get().engine = engine;   // 仮の機器が見る相手は元の画面のまま (b が消えた後に触れないように)
            b.mc.setSize(1200, 800);
            b.mc.createComponentSnapshot(b.mc.getLocalBounds());
        } });
    }

    // 録っては消してもくり返しても、波形の控えファイルが大きくならない
    void testWaveformFileDoesNotGrow()
    {
        beginTest("the saved waveforms do not grow with thrown-away takes");
        const auto saved = file.getParentDirectory().getChildFile("Cache").getChildFile("thumbnails.bin");
        auto take = [this]
        {
            auto* t = track(Vocal);
            app->seek(14.0); app->arm(t); app->record(0.3); app->arm(t, false);
            waitForWaveforms(); undoAll();
            app->saveTo(file);
        };
        take();
        const auto first = saved.getSize();
        expect(first > 1000, "waveforms are saved");
        for (int i = 0; i < 5; ++i) take();
        expect(saved.getSize() < first + 500, "five more takes do not add up");   // 取り消した最後の 1 つ分 (約 530 バイト) の長さの差だけ
    }

    void tidy()
    {
        const TidyPool pool;
        app->undo().clearUndoHistory();
        app->engine().preparePlayback(app->tracks());   // 停止中に消したクリップは、次の再生の準備で片付く
        app->engine().preparePlayback(app->tracks());
        settle(3); pump(60);
        FlowDevice::get().forgetBlocks();
    }

    // 後半のくり返しで増え続けるものが無いか
    void repeat(Action& act, int rounds)
    {
        beginTest(act.name);
        const int warm = juce::jmax(2, rounds / 3), half = (rounds - warm) / 2;
        std::vector<double> ms;
        auto go = [&](int n) { for (int i = 0; i < n; ++i) { const auto t = juce::Time::getMillisecondCounterHiRes(); { const TidyPool pool; act.run(); } ms.push_back(juce::Time::getMillisecondCounterHiRes() - t); } tidy(); return Usage::now(); };
        const auto u0 = go(warm), u1 = go(half), u2 = go(half);
        const double b1 = (u1.blocks - u0.blocks) / half, b2 = (u2.blocks - u1.blocks) / half;
        const double k1 = (u1.bytes - u0.bytes) / half / 1024.0, k2 = (u2.bytes - u1.bytes) / half / 1024.0;
        auto mean = [&](size_t from, size_t n) { double s = 0; for (size_t i = from; i < from + n; ++i) s += ms[i]; return s / (double) n; };
        juce::String line;
        line << act.name.paddedRight(' ', 34) << " blocks/round " << juce::String(b1, 1).paddedLeft(' ', 8) << juce::String(b2, 1).paddedLeft(' ', 8)
             << "  KB/round " << juce::String(k1, 1).paddedLeft(' ', 8) << juce::String(k2, 1).paddedLeft(' ', 8)
             << "  threads " << u0.threads << ">" << u2.threads << "  files " << u0.files << ">" << u2.files
             << "  ms " << juce::String(mean((size_t) warm, (size_t) half), 0) << ">" << juce::String(mean((size_t) (warm + half), (size_t) half), 0);
        if (juce::jmin(b1, b2) > 1.0) line << "  grown:" << u2.grownSince(u0, half * 2);
        logMessage("  " + line);
        expectNoDialog(act.name);
        if (! Usage::counted()) return;
        const double slack = rounds < 30 ? 3.0 : 1.0;   // 回数が少ない時は、描画などの控えが埋まる分が大きく見える
        expect(juce::jmin(k1, k2) <= act.allowedKb * slack, "memory keeps growing: " + line);
        expect(u2.threads - u0.threads <= 4, "threads keep growing: " + line);
        expect(u2.files - u0.files <= 2, "open files keep growing: " + line);
    }

    // 混ぜた操作を長く続ける。1 分ごとに様子を書き出す
    void mixed(double minutes)
    {
        beginTest("mixed for " + juce::String(minutes) + " minutes");
        juce::Random r(20261223);
        const auto start = juce::Time::getMillisecondCounterHiRes();
        auto elapsed = [&] { return (juce::Time::getMillisecondCounterHiRes() - start) / 60000.0; };
        double next = 0.0; int done = 0;
        std::map<juce::String, std::pair<double, int>> firstTimes, lastTimes;
        while (elapsed() < minutes)
        {
            auto& act = actions[(size_t) r.nextInt((int) actions.size())];
            const auto t = juce::Time::getMillisecondCounterHiRes();
            { const TidyPool pool; act.run(); } ++done;
            const double took = juce::Time::getMillisecondCounterHiRes() - t;
            auto& slot = (elapsed() < minutes * 0.25 ? firstTimes : lastTimes)[act.name];
            if (elapsed() < minutes * 0.25 || elapsed() > minutes * 0.75) { slot.first += took; ++slot.second; }
            if (done % 200 == 0) app->undo().clearUndoHistory();
            if (elapsed() >= next)
            {
                tidy();
                const auto u = Usage::now();
                logMessage("  " + juce::String(elapsed(), 1) + " min  " + juce::String(done) + " actions  blocks " + juce::String(u.blocks, 0) + "  MB "
                           + juce::String(u.bytes / 1048576.0, 1) + "  footprint " + juce::String(u.footprint / 1048576.0, 0) + "  threads " + juce::String(u.threads) + "  files " + juce::String(u.files));
                next = elapsed() + juce::jmax(1.0, minutes / 60.0);
                expectNoDialog("while mixing");
            }
        }
        for (auto& [name, f] : firstTimes)
            if (auto l = lastTimes.find(name); l != lastTimes.end() && f.second > 0 && l->second.second > 0)
                logMessage("  " + name.paddedRight(' ', 34) + " ms " + juce::String(f.first / f.second, 0) + " > " + juce::String(l->second.first / l->second.second, 0));
        expect(app->tracks().getTrackCount() == 3, "the song is still whole");
    }
};
static SoakTests soakTests;
