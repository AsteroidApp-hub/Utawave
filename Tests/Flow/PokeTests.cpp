// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 画面をでたらめに触り続けるテスト。ボタン・つまみ・一覧・右クリックのメニュー・マウス・キーを、再生や
// 録音の最中も含めて何でも触る。1 操作ごとの正しさは SessionTests が見るので、ここで見るのは次だけ:
//   ・落ちない / 固まらない (メモリ検査版 -DUTAWAVE_SANITIZE=address で動かすと、消した物を触る誤りも見つかる)
//   ・出力に壊れた値 (NaN) が出ない
//   ・最後に全部元に戻して全部やり直すと、触り終わった時と同じ中身になる。開き直しても同じ
// ファイル選択・外部のアプリやブラウザ・本物の音声機器/MIDI 機器につながるものは触らない。
// 種と長さ: UTAWAVE_POKE_SEEDS=開始,個数  UTAWAVE_POKE_STEPS=操作の回数  UTAWAVE_POKE_VERBOSE=1 (操作を表示)

#include "Poker.h"

namespace
{

struct FlowPoke : FlowTest
{
    FlowPoke() : FlowTest("poke everything") {}

    void runTest() override
    {
        int first = 1, count = 3;
        const auto env = juce::StringArray::fromTokens(juce::SystemStats::getEnvironmentVariable("UTAWAVE_POKE_SEEDS", {}), ",", "");
        if (env.size() == 2) { first = env[0].getIntValue(); count = env[1].getIntValue(); }
        const int steps = juce::SystemStats::getEnvironmentVariable("UTAWAVE_POKE_STEPS", "150").getIntValue();
        for (int seed = first; seed < first + count; ++seed) { beginTest("seed " + juce::String(seed)); runSeed(seed, steps); }
    }

    void runSeed(int seed, int steps)
    {
        App app;
        app.mc.setSize(1400, 900);
        const auto f = projectPath("Poke" + juce::String(seed));
        create(app, f);
        app.toolbar().onImport = nullptr;
        Poker p { app, f, juce::Random((juce::int64) ((juce::uint64) seed * 0x9E3779B97F4A7C15ull)), {}, {},
                  juce::SystemStats::getEnvironmentVariable("UTAWAVE_POKE_VERBOSE", {}).isNotEmpty() };
        for (int i = 0; i < 3; ++i)
        {
            p.wavs.push_back(root.getChildFile("src" + juce::String(i) + ".wav"));
            if (! p.wavs.back().existsAsFile()) writeTone(p.wavs.back(), 1.0 + i * 0.9, 220.0 * (i + 1));
        }
        for (int i = 0; i < 2; ++i) FLOW_GET(app.mc, importAudioFilesAtDrop)({ p.wavs[(size_t) i] }, 0.5 * i, -1);
        app.headers().onAddMidiTrack();
        app.arm(app.addTrack());

        FlowDevice::get().brokenOutput = 0;
        for (int i = 0; i < steps; ++i)
        {
            p.step();
            pump(p.chance(0.1) ? 120 : 6);
            p.closeModals();
            if (p.stuck.isNotEmpty()) { report(p, seed, "a window that cannot be closed: " + p.stuck); return; }
            if (const int bad = FlowDevice::get().brokenOutput.exchange(0); bad > 0) { report(p, seed, "broken values in the output"); return; }
        }

        // 片付け
        if (app.playing() || app.recording()) app.pressStop();
        for (int i = juce::TopLevelWindow::getNumTopLevelWindows(); --i >= 0;)
            if (auto* d = dynamic_cast<juce::DocumentWindow*>(juce::TopLevelWindow::getTopLevelWindow(i))) d->closeButtonPressed();
        pump(150);
        p.closeModals();
        dialogs->takeProblems();   // 触った結果の案内 (書き出す物が無い等) は出てよい

        auto state = [&] { FLOW_GET(app.mc, saveProjectTo)(f, false); return songState(f); };
        const auto end = state();
        int n = 0;
        while (app.undo().canUndo() && n < 2000) { app.pressUndo(); ++n; }
        for (int i = 0; i < n; ++i) app.pressRedo();
        if (const auto s = state(); s != end) report(p, seed, "undo everything, redo everything: " + firstDifference(end, s));
        expect(app.mc.openExistingProject(f), "opens again");
        pump(50);
        if (const auto s = state(); s != end) report(p, seed, "open again: " + firstDifference(end, s));
        dialogs->takeProblems();
    }

    void report(const Poker& p, int seed, const juce::String& what)
    {
        juce::String m = "seed " + juce::String(seed) + ": " + what + "\n  last steps:";
        for (int i = juce::jmax(0, p.log.size() - 20); i < p.log.size(); ++i) m << "\n    " << i << " " << p.log[i];
        expect(false, m);
    }
};
static FlowPoke flowPoke;

} // namespace
