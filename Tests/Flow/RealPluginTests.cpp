// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 本物の VST3 プラグインを、アプリの中でひととおり使うテスト (手元だけ。CI では何もしない)。
//   UTAWAVE_REAL_PLUGIN_LIST=一覧の xml (~/Library/Utawave/plugin_list.xml の写し)
//   UTAWAVE_REAL_PLUGIN=プラグインの名前
// 固まる・落ちるプラグインがあるので、1 回の起動で 1 つだけ試す。結果は "REAL|名前|段階|結果" の行で出す。
// ホームフォルダは一時フォルダに差し替えてあるため、普段の設定は変わらない (体験版の動作になるものもある)

#include "FlowCommon.h"
#include "../../Source/Edit/PluginActions.h"
#include "../../Source/VST/PluginChain.h"
#include "../../Source/VST/PluginManager.h"

namespace peek
{
    FLOW_EXPOSE(pluginManager,           PluginManager MainComponent::*)
    FLOW_EXPOSE(pendingPluginRestores,   std::vector<ProjectManager::DeferredPlugin> MainComponent::*)
    FLOW_EXPOSE(makeChainResolver,       std::function<PluginChain*()> (MainComponent::*)(Track*))
    FLOW_EXPOSE(openPluginEditor,        void (MainComponent::*)(int, int))
    FLOW_EXPOSE(togglePluginBypassUndoable, void (MainComponent::*)(int, int))
}

class RealPluginTests : public FlowTest
{
public:
    RealPluginTests() : FlowTest("a real plugin") {}

    void runTest() override
    {
        const auto listFile = juce::SystemStats::getEnvironmentVariable("UTAWAVE_REAL_PLUGIN_LIST", {});
        beginTest("a real plugin");
        if (listFile.isEmpty()) { expect(true); return; }
        juce::KnownPluginList list;
        const auto xml = juce::parseXML(juce::File(listFile));
        expect(xml != nullptr, "the list can be read");
        if (xml == nullptr) return;
        list.recreateFromXml(*xml);
        const auto name = juce::SystemStats::getEnvironmentVariable("UTAWAVE_REAL_PLUGIN", {});
        for (const auto& t : list.getTypes()) if (t.name == name) desc = t;
        if (desc.name.isEmpty()) { expect(false, "no such plugin"); return; }
        use();
    }

private:
    juce::PluginDescription desc;

    void say(const juce::String& step, const juce::String& result) { std::cout << "REAL|" << desc.name << "|" << step << "|" << result << std::endl; }
    void check(bool ok, const juce::String& step, const juce::String& detail)
    {
        expect(ok, desc.name + " / " + step + ": " + detail);
        say(step, (ok ? "ok " : "NG ") + detail);
    }
    void noDialogs(const juce::String& step)
    {
        pump(60);
        const auto p = dialogs->takeProblems();
        check(p.isEmpty(), step + " notices", p.joinIntoString(" / "));
    }
    static PluginChain& chain(App& a, int t) { return a.tracks().getTrack(t)->getPluginChain(); }

    // 曲を書き出した時の音。壊れた値が無く、鳴っているか
    juce::AudioBuffer<float> render(App& a, const juce::String& step)
    {
        a.engine().preparePlayback(a.tracks());
        juce::AudioBuffer<float> b;
        a.engine().renderOfflineRange(0.0, 2.0, b, {}, {}, false, true);
        int bad = 0;
        for (int ch = 0; ch < b.getNumChannels(); ++ch)
            for (int i = 0; i < b.getNumSamples(); ++i) bad += std::isfinite(b.getSample(ch, i)) ? 0 : 1;
        check(b.getNumSamples() == (int) (2.0 * kSr) && bad == 0, step, "peak " + juce::String(b.getMagnitude(0, b.getNumSamples()), 3) + " bad " + juce::String(bad));
        return b;
    }
    // つまみの値 (0〜1)。読み取り専用のメーター類は除く
    static std::vector<float> values(juce::AudioPluginInstance& p)
    {
        std::vector<float> v;
        for (auto* q : p.getParameters()) v.push_back(q->isAutomatable() ? q->getValue() : 0.0f);
        return v;
    }

    void use()
    {
        App a;
        a.mc.setSize(1400, 900);
        auto& pm = FLOW_GET(a.mc, pluginManager);
        pm.getKnownPluginListRW().addType(desc);
        const auto file = projectPath("Real");
        create(a, file);
        const auto wav = file.getParentDirectory().getChildFile("Audio").getChildFile("voice.wav");
        writeTone(wav, 3.0, 330.0);
        if (desc.isInstrument)
        {
            a.headers().onAddMidiTrack();
            auto* c = a.tracks().getTrack(0)->addMidiClip(0.0, 2.0);
            c->getSequence().addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0.1);
            c->getSequence().addEvent(juce::MidiMessage::noteOff(1, 60), 1.5);
            c->getSequence().updateMatchedPairs();
            a.tracks().getTrack(0)->setSynthEnabled(false);
        }
        else a.addTrack()->addClipToLane0(wav, 0.0, 3.0);

        // 挿す
        say("create", "start");
        auto t0 = juce::Time::getMillisecondCounterHiRes();
        juce::String error;
        auto made = pm.createInstance(desc, kSr, 512, error);
        if (made == nullptr) { say("create", "NOT CREATED " + error); expect(true); return; }   // 認証切れなど。アプリは動き続けている
        a.undo().beginNewTransaction();
        a.undo().perform(new EditActions::PluginSlotAction(FLOW_GET(a.mc, makeChainResolver)(a.tracks().getTrack(0)), 0, std::move(made), [] {}, [](juce::AudioPluginInstance*) {}));
        auto* p = chain(a, 0).getPlugin(0);
        check(p != nullptr, "create", juce::String(juce::Time::getMillisecondCounterHiRes() - t0, 0) + " ms, " + juce::String(p != nullptr ? p->getParameters().size() : 0)
              + " parameters, latency " + juce::String(p != nullptr ? p->getLatencySamples() : 0));
        if (p == nullptr) return;
        noDialogs("create");

        // 再生
        say("play", "start");
        FlowDevice::get().brokenOutput = 0; FlowDevice::get().takeOutputPeak();
        a.seek(0.0); a.pressPlay(); pump(700); a.pressStop(); pump(60);
        check(FlowDevice::get().brokenOutput == 0, "play", "peak " + juce::String(FlowDevice::get().takeOutputPeak(), 3));
        noDialogs("play");

        // 画面を 2 回開き閉め (2 回目は再生中)
        for (int i = 0; i < 2; ++i)
        {
            const auto step = "window " + juce::String(i + 1);
            say(step, "start");
            if (i == 1) { a.seek(0.0); a.pressPlay(); }
            const int before = juce::TopLevelWindow::getNumTopLevelWindows();
            t0 = juce::Time::getMillisecondCounterHiRes();
            FLOW_GET(a.mc, openPluginEditor)(0, 0);
            const double took = juce::Time::getMillisecondCounterHiRes() - t0;
            pump(700);
            juce::DocumentWindow* w = nullptr;
            for (int k = 0; k < juce::TopLevelWindow::getNumTopLevelWindows() && w == nullptr; ++k)
                w = dynamic_cast<juce::DocumentWindow*>(juce::TopLevelWindow::getTopLevelWindow(k));
            check(w != nullptr, step, juce::String(took, 0) + " ms, " + (w != nullptr ? w->getBounds().toString() : juce::String("no window")));
            if (w != nullptr) w->closeButtonPressed();
            pump(150);
            if (i == 1) a.pressStop();
            check(juce::TopLevelWindow::getNumTopLevelWindows() == before, step + " closed", {});
            noDialogs(step);
        }

        // つまみを 1 つ動かして保存 → 開き直す
        say("save", "start");
        juce::String moved = "none";
        for (auto* q : p->getParameters())
            if (q->isAutomatable() && ! q->isBoolean() && ! q->getName(60).containsIgnoreCase("bypass") && ! q->getName(60).startsWith("MIDI CC"))
            {
                const bool big = q->getValue() > 0.5f, few = q->getNumSteps() < 5;   // 段の少ないものは端の値にする
                q->setValueNotifyingHost(big ? (few ? 0.0f : 0.25f) : (few ? 1.0f : 0.75f)); moved = q->getName(40); break;
            }
        pump(200);
        const auto want = values(*p);
        t0 = juce::Time::getMillisecondCounterHiRes();
        check(a.saveTo(file), "save", juce::String(juce::Time::getMillisecondCounterHiRes() - t0, 0) + " ms, moved " + moved);
        const auto before = render(a, "export");
        say("open", "start");
        t0 = juce::Time::getMillisecondCounterHiRes();
        check(a.mc.openExistingProject(file), "open", {});
        waitFor([&] { return FLOW_GET(a.mc, pendingPluginRestores).empty(); }, 30000);
        pump(300);
        p = chain(a, 0).getPlugin(0);
        check(p != nullptr, "opened again", juce::String(juce::Time::getMillisecondCounterHiRes() - t0, 0) + " ms");
        noDialogs("open");
        if (p == nullptr) return;
        const auto got = values(*p);
        int differ = 0; juce::String names;
        for (size_t i = 0; i < juce::jmin(want.size(), got.size()); ++i)
            if (std::abs(want[i] - got[i]) > 0.02f) { if (++differ <= 4) names << " " << p->getParameters()[(int) i]->getName(30) << " " << juce::String(want[i], 3) << ">" << juce::String(got[i], 3); }
        say("settings", differ == 0 && want.size() == got.size() ? "ok " + juce::String(want.size()) + " values" : "DIFFER " + juce::String(differ) + " of " + juce::String(want.size()) + names);

        // 開き直した後の書き出し・バイパス・複製・削除して戻す
        const auto after = render(a, "export again");
        say("same sound", "peak " + juce::String(before.getMagnitude(0, before.getNumSamples()), 3) + " / " + juce::String(after.getMagnitude(0, after.getNumSamples()), 3));
        say("edit", "start");
        FLOW_GET(a.mc, togglePluginBypassUndoable)(0, 0); pump(60);
        FLOW_GET(a.mc, togglePluginBypassUndoable)(0, 0); pump(60);
        a.headers().onTrackDuplicateRequest(0, false); pump(100);
        check(a.tracks().getTrackCount() == 2 && chain(a, 1).getPlugin(0) != nullptr, "duplicate", {});
        a.headers().onTracksDeleteRequest({ 0 }); pump(60);
        a.pressUndo(); pump(60);
        check(a.tracks().getTrackCount() == 2 && chain(a, 0).getPlugin(0) == p, "delete and undo", {});
        a.seek(0.0); a.pressPlay(); pump(300); a.pressStop();
        check(FlowDevice::get().brokenOutput == 0, "play two", {});
        noDialogs("edit");
        say("close", "start");
        a.undo().clearUndoHistory();
        create(a, projectPath("Real next"));
        pump(100);
        noDialogs("close");
        say("all", "done");
    }
};
static RealPluginTests realPluginTests;
