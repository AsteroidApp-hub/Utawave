// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 画面の作り直しで、見た目と動きが変わっていないことを確かめるためのテスト。
// でたらめに触り (再生・録音はしない)、1 操作ごとに 画面の画像・開いたメニューの項目・曲の中身 の指紋を取る。
//   ・ふだんは、同じ操作を 2 回して記録が同じになることを見る (= 画面が、触った順だけで決まる)
//   ・UTAWAVE_SCREEN_TRACE=ファイル で記録を書き出す。作り直しの前後で書き出して比べる
//   ・種と長さ: UTAWAVE_SCREEN_SEEDS=開始,個数  UTAWAVE_SCREEN_STEPS=操作の回数  UTAWAVE_SCREEN_PICTURES=フォルダ (画像も残す)

#include "Poker.h"
#include "../PictureHash.h"
#include "../../Source/AppColours.h"

namespace peek
{
    FLOW_EXPOSE(masterPanel, MasterPanel MainComponent::*)
}

namespace
{

struct ZoomButtonsTest : FlowTest
{
    ZoomButtonsTest() : FlowTest("timeline zoom buttons") {}

    void runTest() override
    {
        beginTest("the two groups change and reset only their own axis");
        App app;
        create(app, projectPath("Zoom"));
        app.mc.setSize(1400, 900);
        auto& view = app.timeline();
        const auto corner = view.getLocalBounds().getBottomRight();
        const auto dir = juce::SystemStats::getEnvironmentVariable("UTAWAVE_ZOOM_IMAGE", {});
        if (dir.isNotEmpty())
        {
            const auto edge = app.mc.getLocalPoint(&view, corner);
            const auto area = juce::Rectangle<int>(edge.x - 153, edge.y - 95, 173, 116);
            juce::FileOutputStream out(juce::File(dir).getChildFile("zoom.png"));
            expect(out.openedOk() && out.setPosition(0) && out.truncate().wasOk()
                   && juce::PNGImageFormat().writeImageToStream(app.mc.createComponentSnapshot(area, false, 3.0f), out));
        }

        const auto press = [&](int left, int up)
        {
            auto* b = dynamic_cast<juce::Button*>(view.getComponentAt(corner.translated(-left, -up)));
            expect(b != nullptr, "button at " + juce::String(left) + ", " + juce::String(up));
            if (b == nullptr) return;
            expect(b->getWidth() == 18 && b->getHeight() == 18 && b->getTooltip().isNotEmpty());
            b->triggerClick();
            pump(90);
        };
        // 記号は、すぐ下の帯の文字と同じ色 (それより明るいと、そこだけ目立つ)
        for (const auto place : { juce::Point<int>(63, 9), { 45, 9 }, { 27, 9 }, { 9, 63 }, { 9, 45 }, { 9, 27 } })
            if (auto* b = view.getComponentAt(corner.translated(-place.x, -place.y)); b != nullptr && b != &view)
            {
                const auto picture = b->createComponentSnapshot(b->getLocalBounds(), false, 3.0f);
                int brightest = 0;
                for (int y = 0; y < picture.getHeight(); ++y)
                    for (int x = 0; x < picture.getWidth(); ++x)
                        brightest = juce::jmax(brightest, (int) picture.getPixelAt(x, y).getGreen());
                expectWithinAbsoluteError(brightest, (int) AppColours::textDim.getGreen(), 2, "as dim as the text in the status bar");
            }

        view.zoomToFitAll();
        const double fitted = view.getHorizontalZoom();
        view.setHorizontalZoom(40);
        press(45, 9);
        expectEquals(view.getHorizontalZoom(), 80.0);
        press(63, 9);
        expectEquals(view.getHorizontalZoom(), 40.0);
        press(9, 63);
        expectEquals(view.getScene().waveformZoom, 1.5);
        press(27, 9);
        expectEquals(view.getHorizontalZoom(), fitted);
        expectEquals(view.getScene().waveformZoom, 1.5);
        press(9, 45);
        expectEquals(view.getScene().waveformZoom, 1.0);
        press(9, 45);
        press(9, 27);
        expectEquals(view.getScene().waveformZoom, 1.0);
        expectEquals(view.getHorizontalZoom(), fitted);
    }
};
static ZoomButtonsTest zoomButtonsTest;

struct FlowScreenTrace : FlowTest
{
    FlowScreenTrace() : FlowTest("same touch, same screen") {}

    void runTest() override
    {
        const auto env = [](const char* n, const char* d) { return juce::SystemStats::getEnvironmentVariable(n, d); };
        const auto seeds = juce::StringArray::fromTokens(env("UTAWAVE_SCREEN_SEEDS", "1,1"), ",", "");
        const auto out   = env("UTAWAVE_SCREEN_TRACE", {});
        const int  steps = env("UTAWAVE_SCREEN_STEPS", out.isEmpty() ? "40" : "150").getIntValue();
        pictures = env("UTAWAVE_SCREEN_PICTURES", {});
        juce::StringArray all;
        for (int i = 0; i < seeds[1].getIntValue(); ++i)
        {
            const int seed = seeds[0].getIntValue() + i;
            beginTest("seed " + juce::String(seed));
            const auto a = run(seed, steps);
            if (out.isNotEmpty()) { all.addArray(a); continue; }
            const auto b = run(seed, steps);
            for (int n = 0; n < juce::jmax(a.size(), b.size()); ++n)
                if (a[n] != b[n]) { expect(false, "the second time was different\n" + restOfStep(a, n) + "\n    --- second time\n" + restOfStep(b, n)); break; }
            expectEquals(a.size(), b.size());
        }
        if (out.isNotEmpty()) juce::File(out).replaceWithText(all.joinIntoString("\n") + "\n");
    }

private:
    juce::String pictures;

    // n 行目から、その 1 手の終わり (何をしたかを書いた行) まで
    static juce::String restOfStep(const juce::StringArray& lines, int n)
    {
        juce::StringArray out;
        for (; n < lines.size(); ++n) { out.add("    " + lines[n]); if (lines[n].startsWith("seed")) break; }
        return out.joinIntoString("\n");
    }

    static juce::String hex(const juce::String& s) { return juce::String::toHexString((juce::int64) s.hashCode64()).substring(0, 10); }

    juce::String look(juce::Component& c, const juce::String& name) const
    { return pictureHash(c, pictures.isNotEmpty() ? juce::File(pictures).getChildFile(name + ".png") : juce::File()); }

    juce::StringArray run(int seed, int steps)
    {
        FlowDevice::get().silent = true;   // 入力メーターを動かさない
        forgetSettings();                  // 前の回で変えた表示の倍率などを引き継がない (小さい画面では窓の大きさが変わる)
        App app;
        app.mc.setSize(1400, 900);
        const auto f = projectPath("Look" + juce::String(seed));
        f.getParentDirectory().deleteRecursively();
        create(app, f);
        app.toolbar().onImport = nullptr;
        app.toolbar().onPlay   = [] {};
        app.toolbar().onRecord = [] {};
        juce::StringArray lines;
        Poker p { app, f, juce::Random((juce::int64) ((juce::uint64) seed * 0x9E3779B97F4A7C15ull)), {}, {},
                  juce::SystemStats::getEnvironmentVariable("UTAWAVE_POKE_VERBOSE", {}).isNotEmpty(), true };
        p.seen = [&](const juce::String& what) { lines.add("    " + what.replaceCharacter('\n', '|')); };
        for (int i = 0; i < 3; ++i)
        {
            p.wavs.push_back(root.getChildFile("src" + juce::String(i) + ".wav"));
            if (! p.wavs.back().existsAsFile()) writeTone(p.wavs.back(), 1.0 + i * 0.9, 220.0 * (i + 1));
        }
        for (int i = 0; i < 2; ++i) app.importer().dropAudio({ p.wavs[(size_t) i] }, 0.5 * i, -1);
        app.headers().onAddMidiTrack();
        app.addTrack();

        for (int i = 0; i < steps; ++i)
        {
            const int logged = p.log.size();
            p.step();
            p.closeModals();
            if (p.stuck.isNotEmpty()) { expect(false, "a window that cannot be closed: " + p.stuck); break; }
            settle(2);
            waitFor([&] { bool ready = true; app.tracks().forEachAudioClip([&](AudioClip& c) { ready = ready && c.getThumbnail().isFullyLoaded(); return ready; }); return ready; });
            settle(1);
            waitUntilStill(app.mc);
            juce::String did;
            for (int k = logged; k < p.log.size(); ++k) did << (k > logged ? " ; " : "") << p.log[k];
            const auto name = "s" + juce::String(seed) + "_" + juce::String(i).paddedLeft('0', 3) + "_";
            juce::String line = "seed " + juce::String(seed) + " " + juce::String(i) + " "
                + look(app.headers(), name + "headers") + " " + look(app.timeline(), name + "timeline") + " " + look(app.toolbar(), name + "toolbar") + " "
                + look(FLOW_GET(app.mc, masterPanel), name + "master");
            for (int w = 0; w < juce::TopLevelWindow::getNumTopLevelWindows(); ++w)
                if (auto* roll = findPart<PianoRollEditor>(*juce::TopLevelWindow::getTopLevelWindow(w)))
                    line << " roll " << look(*roll, name + "roll" + juce::String(w));
            line << " song " << hex(songStateNow(app, f)) << " undo " << app.undo().getUndoDescriptions().size() << " | " << did;
            lines.add(line);
        }
        for (int i = juce::TopLevelWindow::getNumTopLevelWindows(); --i >= 0;)
            if (auto* d = dynamic_cast<juce::DocumentWindow*>(juce::TopLevelWindow::getTopLevelWindow(i))) d->closeButtonPressed();
        pump(100);
        p.closeModals();
        dialogs->takeProblems();
        return lines;
    }
    // 時間で変わる見た目を待つ・消す: 押したボタンは 0.1 秒へこんだまま / 文字の入力位置は点滅する
    static void waitUntilStill(juce::Component& main)
    {
        std::vector<juce::Component*> roots { &main };
        for (int w = 0; w < juce::TopLevelWindow::getNumTopLevelWindows(); ++w) roots.push_back(juce::TopLevelWindow::getTopLevelWindow(w));
        const auto pressed = [](auto&& self, juce::Component& c) -> bool
        {
            if (auto* b = dynamic_cast<juce::Button*>(&c); b != nullptr && b->isDown()) return true;
            if (dynamic_cast<juce::CaretComponent*>(&c) != nullptr) c.setVisible(false);
            for (auto* k : c.getChildren()) if (self(self, *k)) return true;
            return false;
        };
        waitFor([&] { for (auto* c : roots) if (pressed(pressed, *c)) return false; return true; }, 1000);
        // ボタンの上にマウスがある時の色は、戻るタイミングが揺れるので普段の色にそろえる
        const auto rest = [](auto&& self, juce::Component& c) -> void
        {
            if (auto* b = dynamic_cast<juce::Button*>(&c)) b->setState(juce::Button::buttonNormal);
            for (auto* k : c.getChildren()) self(self, *k);
        };
        for (auto* c : roots) rest(rest, *c);
    }
    static juce::String songStateNow(App& app, const juce::File& f)
    {
        app.session().saveTo(f, false);
        return songState(f);
    }
};
static FlowScreenTrace flowScreenTrace;

} // namespace
