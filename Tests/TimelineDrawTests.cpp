// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// タイムラインの描画のテスト。画面に出ていない TimelineView を画像に描かせて確かめる。
//   ・細い帯だけを描き直しても、全体を描いた時と同じ絵になる (再生中・録音中は細い帯だけを描き直している)
//   ・作り置きの波形画像を使っても、作り直した時と同じ絵になる (移動 / 左右端の変更 / スクロールの後)
//   ・印や色 (選択・フェード・重なり・採用中のテイク・録音中・フォルダ・音量の線…) が、出るべき所にだけ出る
// 描画を作り直す時は UTAWAVE_DRAW_TRACE=ファイル で全場面の絵の指紋を書き出し、前と後で比べる。
// UTAWAVE_DRAW_PICTURES=フォルダ で絵そのものを残す。

#include <JuceHeader.h>
#include "../Source/UI/TimelineView.h"
#include "../Source/Tracks/TrackManager.h"
#include "../Source/Tracks/MidiClip.h"
#include "../Source/AppColours.h"

namespace
{
using Mods = juce::ModifierKeys;
constexpr double kPxPerSec = 200.0;

struct DrawScene
{
    juce::File               folder;
    juce::AudioFormatManager fmt;
    TrackManager             tm { fmt };
    juce::UndoManager        undo;
    TimelineView             tv { tm };
    juce::Component&         comp { tv };
    AppSettings              settings;
    std::vector<std::unique_ptr<AudioClip>> deferred;
    juce::Point<float>       pressedAt;

    explicit DrawScene(const juce::File& f) : folder(f)
    {
        fmt.registerBasicFormats();
        settings.snapMode = SnapMode::Off;
        settings.toolMode = ToolMode::Click;
        tv.setAppSettings(settings);
        tv.setBpm(120.0);
        tv.setSize(1200, 700);
        tv.setHorizontalZoom(kPxPerSec / 2.0);
        tv.setUndoManager(&undo);
        tv.setEditBeforeChangeCallback([this](std::vector<std::unique_ptr<AudioClip>>&& gone) { for (auto& c : gone) deferred.push_back(std::move(c)); });
        tv.onSetSelectionRange = [this](double a, double b) { tv.setSelectionRange(a, b, b > a + 0.001); };
    }

    AudioClip* clip(int track, int lane, double at, double len, double offset = 0.0, const char* file = "a")
    {
        auto* t = tm.getTrack(track);
        auto* c = t->ensureLane(lane)->addClip(folder.getChildFile(juce::String(file) + ".wav"), at, len, t->getFormatManager(), t->getThumbnailCache());
        c->setFileOffset(offset); c->setFadeInSecs(0.0); c->setFadeOutSecs(0.0); c->setName("clip");
        return c;
    }
    // 波形の読み込みが終わるまで待つ (途中の絵を比べないように)
    bool ready()
    {
        tv.refresh();
        const auto until = juce::Time::getMillisecondCounter() + 20000;
        while (juce::Time::getMillisecondCounter() < until)
        {
            bool all = true;
            tm.forEachAudioClip([&](AudioClip& c) { if (! c.getThumbnail().isFullyLoaded()) all = false; return all; });
            if (all) return true;
            juce::MessageManager::getInstance()->runDispatchLoopUntil(5);
        }
        return false;
    }
    void forgetWaveImages() { tm.forEachAudioClip([](AudioClip& c) { c.getWaveformCache() = {}; return true; }); }

    juce::Rectangle<int> row(int track, int lane = 0)
    {
        auto* t = tm.getTrack(track);
        const auto a = tv.getScene().layout.area();
        return { a.getX(), a.getY() + tm.getTrackY(track) + t->getLaneTop(lane) - tv.getScrollY(), a.getWidth(), t->getLaneRowHeight(lane) };
    }
    int x(double secs) { return tv.getScene().layout.area().getX() + (int) (secs * kPxPerSec - tv.getScrollX()); }

    juce::Image shot(float scale = 1.0f) { return tv.createComponentSnapshot(tv.getLocalBounds(), false, scale); }
    // 一部だけを描き直した絵 (残りは前の絵のまま)
    juce::Image repaintOnly(juce::Image before, juce::Rectangle<int> strip)
    {
        auto img = before.createCopy();
        juce::Graphics g(img);
        g.reduceClipRegion(strip);
        tv.paintEntireComponent(g, true);
        return img;
    }

    juce::MouseEvent event(juce::Point<float> p, int mods)
    {
        const auto now = juce::Time::getCurrentTime();
        return { juce::Desktop::getInstance().getMainMouseSource(), p, Mods(mods), 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &tv, &tv, now, pressedAt, now, 1, false };
    }
    void hover(float px, float py, int mods = 0) { pressedAt = { px, py }; comp.mouseMove(event({ px, py }, mods)); }
    void press(float px, float py, int mods = 0) { pressedAt = { px, py }; comp.mouseDown(event({ px, py }, Mods::leftButtonModifier | mods)); }
    void drag (float px, float py, int mods = 0) { comp.mouseDrag(event({ px, py }, Mods::leftButtonModifier | mods)); }
    void release(float px, float py, int mods = 0) { comp.mouseUp(event({ px, py }, Mods::leftButtonModifier | mods)); }
    void click(float px, float py, int mods = 0) { press(px, py, mods); release(px, py, mods); }
};

// 描き直しを頼まれた範囲を集める (画面が無くても、頼み忘れを見つけられる)
struct RepaintWatch : juce::CachedComponentImage
{
    explicit RepaintWatch(juce::RectangleList<int>& a) : area(a) {}
    void paint(juce::Graphics&) override {}
    bool invalidateAll() override { area.add({ 0, 0, 100000, 100000 }); return false; }
    bool invalidate(const juce::Rectangle<int>& r) override { area.add(r); return false; }
    void releaseResources() override {}
    juce::RectangleList<int>& area;
};

// 2 枚の絵の違う所を囲む四角 (色の差が limit 以下は同じとみなす)
juce::Rectangle<int> changed(const juce::Image& a, const juce::Image& b, int limit = 0)
{
    const juce::Image::BitmapData da(a, juce::Image::BitmapData::readOnly), db(b, juce::Image::BitmapData::readOnly);
    int x1 = a.getWidth(), y1 = a.getHeight(), x2 = -1, y2 = -1;
    const int bytes = da.width * da.pixelStride;
    for (int y = 0; y < da.height; ++y)
    {
        const auto* p = da.getLinePointer(y); const auto* q = db.getLinePointer(y);
        if (std::memcmp(p, q, (size_t) bytes) == 0) continue;
        for (int i = 0; i < bytes; ++i)
            if (std::abs((int) p[i] - (int) q[i]) > limit)
            { const int x = i / da.pixelStride; x1 = juce::jmin(x1, x); x2 = juce::jmax(x2, x); y1 = juce::jmin(y1, y); y2 = juce::jmax(y2, y); }
    }
    return x2 < 0 ? juce::Rectangle<int>() : juce::Rectangle<int>::leftTopRightBottom(x1, y1, x2 + 1, y2 + 1);
}
// 囲みの中で条件に合う点の数
int countIf(const juce::Image& img, juce::Rectangle<int> r, const std::function<bool(juce::Colour)>& f)
{
    r = r.getIntersection(img.getBounds());
    int n = 0;
    for (int y = r.getY(); y < r.getBottom(); ++y) for (int x = r.getX(); x < r.getRight(); ++x) if (f(img.getPixelAt(x, y))) ++n;
    return n;
}
bool orange(juce::Colour c) { return c.getRed() > 170 && c.getGreen() > 70 && c.getGreen() < 190 && c.getBlue() < 90; }
bool red   (juce::Colour c) { return c.getRed() > 150 && c.getGreen() < 110 && c.getBlue() < 110; }
bool white (juce::Colour c) { return c.getRed() > 225 && c.getGreen() > 225 && c.getBlue() > 225; }
}

class TimelineDrawTests : public juce::UnitTest
{
public:
    explicit TimelineDrawTests(int p) : juce::UnitTest("Timeline drawing " + juce::String(p)), partNo(p) {}

    void runTest() override
    {
        folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("UtawaveDraw_" + juce::Uuid().toString());
        folder.createDirectory();
        write("a", 40.0, 1); write("b", 8.0, 2);
        if (const auto f = juce::SystemStats::getEnvironmentVariable("UTAWAVE_DRAW_TRACE", {}); f.isNotEmpty()) { juce::File(f).deleteFile(); trace = std::make_unique<juce::FileOutputStream>(juce::File(f)); }
        pictures = juce::SystemStats::getEnvironmentVariable("UTAWAVE_DRAW_PICTURES", {});

        switch (partNo)
        {
            case 1:  testEmptyAndGrid(); testClipParts(); testHoverAndDrag(); break;
            case 2:  testBadges(); testGainLine(); testCrossfades(); testTakes(); break;
            case 3:  testRecording(); testFolderAndMidi(); testSelectionRange(); testStretchPreview(); break;
            default: testWaveImages(); break;
        }

        trace.reset();
        folder.deleteRecursively();
    }

private:
    const int  partNo;
    juce::File folder;
    std::unique_ptr<juce::FileOutputStream> trace;
    juce::String pictures;

    void write(const char* name, double secs, int ch)
    {
        const double sr = 8000.0;
        juce::AudioBuffer<float> b(ch, (int) (secs * sr));
        for (int c = 0; c < ch; ++c)
            for (int i = 0; i < b.getNumSamples(); ++i)
            {
                const double t = i / sr;   // 音量が場所ごとに違う (位置のずれが絵に出る)
                b.setSample(c, i, (float) ((0.15 + 0.75 * std::fmod(t * (c == 0 ? 0.73 : 1.31), 1.0)) * std::sin(t * 1900.0 * (c + 1))));
            }
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> os = folder.getChildFile(juce::String(name) + ".wav").createOutputStream();
        std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(os, juce::AudioFormatWriterOptions().withSampleRate(sr).withNumChannels(ch).withBitsPerSample(16)));
        w->writeFromAudioSampleBuffer(b, 0, b.getNumSamples());
    }

    // この場面の絵を記録し、細い帯だけ描き直しても同じ絵になることも見る
    juce::Image look(DrawScene& s, const juce::String& name)
    {
        const auto img = s.shot();
        for (const auto strip : { juce::Rectangle<int>(297, 0, 9, 700), juce::Rectangle<int>(611, 0, 40, 700), juce::Rectangle<int>(0, 180, 1200, 23) })
        {
            // 帯の端の 1 列だけは、なめらかに描く計算の都合でわずかに変わってよい
            const auto diff = changed(img, s.repaintOnly(img, strip), 2);
            expect(diff.isEmpty() || (diff.getWidth() == 1 && (diff.getX() == strip.getX() || diff.getRight() == strip.getRight())),
                   name + ": repainting only " + strip.toString() + " changes " + diff.toString());
        }
        if (trace != nullptr)
            for (const float scale : { 1.0f, 2.0f })
            {
                const auto p = s.shot(scale);
                const juce::Image::BitmapData d(p, juce::Image::BitmapData::readOnly);
                juce::uint64 h = 1469598103934665603ull;
                for (int y = 0; y < d.height; ++y) for (int x = 0; x < d.width * d.pixelStride; ++x) h = (h ^ d.getLinePointer(y)[x]) * 1099511628211ull;
                *trace << name << " x" << (int) scale << " " << juce::String::toHexString((juce::int64) h) << "\n";
            }
        if (pictures.isNotEmpty())
        {
            juce::File(pictures).createDirectory();
            const auto f = juce::File(pictures).getChildFile(name.replaceCharacters(" :/", "___") + ".png"); f.deleteFile();
            juce::FileOutputStream os(f); juce::PNGImageFormat().writeImageToStream(img, os);
        }
        return img;
    }
    // 絵の違いが、この囲みの中だけにあり、しかも実際に違う
    void onlyIn(const juce::Image& a, const juce::Image& b, juce::Rectangle<int> where, const juce::String& what)
    {
        const auto r = changed(a, b);
        expect(! r.isEmpty() && where.contains(r), what + ": changed " + r.toString() + ", allowed " + where.toString());
    }

    void testEmptyAndGrid()
    {
        beginTest("nothing yet, then the grid");
        { DrawScene s(folder); look(s, "no tracks"); }
        DrawScene s(folder);
        s.tm.addTrack("A"); s.tm.addTrack("B"); s.ready();
        const auto none = look(s, "grid off");
        const auto lines = [&](const juce::Image& img)   // 1 行の中で縦線のある場所 (秒)
        {
            juce::StringArray at; const int y = s.row(1).getCentreY();
            for (int x = s.x(0.0) + 1; x < s.x(5.2); ++x)
                if (img.getPixelAt(x, y) != none.getPixelAt(x, y) && img.getPixelAt(x - 1, y) == none.getPixelAt(x - 1, y)) at.add(juce::String((x - s.x(0.0) + 1) / 200.0, 1));
            return at.joinIntoString(" ");
        };
        auto grid = [&](SnapMode m, const juce::String& name) { s.settings.snapMode = m; s.tv.setAppSettings(s.settings); return look(s, name); };
        const auto bars = grid(SnapMode::Bar, "grid bars"), beats = grid(SnapMode::Quarter, "grid beats");
        expectEquals(lines(bars), juce::String("2.0 4.0")); expectEquals(lines(beats), juce::String("0.5 1.0 1.5 2.0 2.5 3.0 3.5 4.0 4.5 5.0"));
        grid(SnapMode::ThirtySecond, "grid 32nd"); grid(SnapMode::EighthT, "grid triplet");
        expect(changed(bars, none).getBottom() - 1 <= s.row(1).getBottom(), "no lines below the last track");
        s.settings.snapMode = SnapMode::Bar; s.settings.meterChanges = { { 1, 3, 4 } }; s.settings.bpmChanges = { { 2.0, 60.0 } };
        s.tv.setAppSettings(s.settings); s.tv.getRuler().setMeterChanges(s.settings.meterChanges); s.tv.getRuler().setBpmChanges(s.settings.bpmChanges);
        expectEquals(lines(look(s, "grid with changes")), juce::String("2.0 5.0"), "3/4 at half the speed from the second bar");
        s.tv.setHorizontalZoom(2.0); look(s, "grid far away");
    }

    void testClipParts()
    {
        beginTest("a clip: fades, colour, selection, narrow ones");
        DrawScene s(folder);
        for (int i = 0; i < 4; ++i) s.tm.addTrack("T" + juce::String(i + 1));
        const auto empty = s.shot();
        auto* c = s.clip(0, 0, 0.5, 2.0); auto* st = s.clip(1, 0, 1.0, 3.0, 1.0, "b");
        for (int i = 0; i < 12; ++i) s.clip(2, 0, 0.3 + i * 0.3, 0.005 * (1 << juce::jmin(i, 5)), 0.1 * i);
        s.clip(3, 0, 5.5, 3.0);   // 右へはみ出す
        expect(s.ready());
        const auto plain = look(s, "clips");
        expect(changed(empty, plain).getX() >= s.x(0.3) - 1);
        const auto area = s.row(0).withLeft(s.x(0.5) - 1).withRight(s.x(2.5) + 1);   // 枠線は半分はみ出す
        c->setFadeInSecs(0.5); c->setFadeOutSecs(0.8);
        const auto fades = look(s, "fades"); onlyIn(plain, fades, area, "the fades");
        c->setFadeInCurve(FadeCurve::EqualPower); c->setFadeOutCurve(FadeCurve::SCurve); onlyIn(fades, look(s, "fade curves"), area, "the shape of the fades");
        c->setFadeInSecs(0.01); c->setFadeOutSecs(0.01); expect(changed(plain, look(s, "tiny fades")).isEmpty(), "very short fades are not drawn");
        c->setColour(juce::Colours::hotpink); onlyIn(plain, look(s, "own colour"), area, "a colour of its own");
        c->setName("another name"); st->setGain(0.3f); look(s, "name and gain");
        s.tv.setSize(1200, 260); s.tv.setScrollY(70); look(s, "scrolled down"); s.tv.setSize(1200, 700); s.tv.setScrollY(0);
        const auto before = s.shot();
        s.click((float) s.x(1.5), (float) s.row(0).getY() + 70.0f);
        const auto selected = look(s, "selected"); onlyIn(before, selected, area.expanded(1, 0), "the selection");
        expect(countIf(selected, area, orange) > 300 && countIf(before, area, orange) == 0, "an orange frame");
        for (const int h : { 30, 60, 190 }) { s.tm.getTrack(0)->setCustomHeight(h); s.tm.getTrack(1)->setCustomHeight(h); s.ready(); look(s, "height " + juce::String(h)); }
    }

    void testHoverAndDrag()
    {
        beginTest("handles appear only under the mouse, and fades hide while dragging others");
        DrawScene s(folder);
        s.tm.addTrack("A"); s.tm.addTrack("B");
        auto* a = s.clip(0, 0, 0.5, 2.0); auto* b = s.clip(1, 0, 1.0, 2.0);
        for (auto* c : { a, b }) { c->setFadeInSecs(0.4); c->setFadeOutSecs(0.4); }
        expect(s.ready());
        const auto away = look(s, "mouse away");
        const auto ra = s.row(0).withLeft(s.x(0.5)).withRight(s.x(2.5));
        s.hover((float) s.x(1.5), (float) ra.getCentreY());
        const auto on = look(s, "mouse on clip"); onlyIn(away, on, ra.withHeight(16), "both corner handles");
        s.hover((float) s.x(0.9), (float) ra.getY() + 5.0f);
        const auto hot = look(s, "mouse on fade handle"); onlyIn(on, hot, ra.withHeight(16).withRight(s.x(1.1)), "the handle under the mouse grows");
        s.tv.setTimeStretchEnabled(true); s.hover((float) s.x(1.5), (float) ra.getCentreY());
        const auto corners = look(s, "stretch corners"); onlyIn(on, corners, ra.expanded(1, 0).withTop(ra.getBottom() - 16), "the stretch corners");
        expect(countIf(corners, ra.withTop(ra.getBottom() - 16), orange) > 40);
        s.hover((float) s.x(0.5) + 3.0f, (float) ra.getBottom() - 5.0f); look(s, "mouse on stretch corner");
        s.tv.setTimeStretchEnabled(false); s.hover(1100.0f, 600.0f); expect(changed(away, s.shot()).isEmpty(), "gone when the mouse leaves");
        s.press((float) s.x(1.5), (float) ra.getY() + 70.0f); s.drag((float) s.x(1.7), (float) ra.getY() + 70.0f);
        const auto moving = look(s, "moving a clip");
        const auto rb = s.row(1).withLeft(s.x(1.0)).withRight(s.x(3.0));
        const auto left = rb.withWidth(80), leftNoFade = [&] { auto r = left; return r; }();
        expect(! changed(away.getClippedImage(leftNoFade), moving.getClippedImage(leftNoFade)).isEmpty(), "the other clip's fades step aside");
        s.release((float) s.x(1.7), (float) ra.getY() + 70.0f); look(s, "moved");
        s.press((float) s.x(1.5), (float) ra.getY() + 70.0f); s.drag((float) s.x(1.5), (float) s.row(1).getCentreY() + 20.0f); look(s, "moving to another track");
        s.release((float) s.x(1.5), (float) s.row(1).getCentreY() + 20.0f); look(s, "dropped on another track");
    }

    void testBadges()
    {
        beginTest("the cut line follows the mouse while Option is down");
        {
            DrawScene s(folder); s.tm.addTrack("A", true, false); s.tm.addTrack("B", true, false);
            s.clip(0, 0, 1.0, 4.0);
            expect(s.ready());
            const float y = (float) s.row(0).getCentreY();
            struct Step { double at; int mods; bool line; };
            auto before = s.shot();
            for (const auto& step : { Step { 2.0, Mods::altModifier, true }, Step { 2.5, Mods::altModifier, true }, Step { 4.0, Mods::altModifier, true },
                                      Step { 4.0, 0, false }, Step { 3.0, Mods::altModifier, true }, Step { 7.0, Mods::altModifier, false } })
            {
                juce::RectangleList<int> asked;
                s.tv.setVisible(true);
                s.tv.setCachedComponentImage(new RepaintWatch(asked));
                s.hover((float) s.x(step.at), y, step.mods);
                s.tv.setCachedComponentImage(nullptr);
                const auto after = s.shot();
                const auto moved = changed(before, after);
                expect(moved.isEmpty() || asked.containsRectangle(moved) || asked.getBounds().contains(moved), "everything that changed is redrawn");
                const juce::Rectangle<int> at(s.x(step.at) - 1, s.row(1).getY(), 3, s.row(1).getHeight());
                expect((countIf(after, at, [](juce::Colour c) { return c.getRed() > 130 && c.getGreen() > 115 && c.getRed() - c.getBlue() > 40; }) > 20) == step.line, "the line is under the mouse");
                before = after;
            }
        }

        beginTest("ARA and stretch marks");
        DrawScene s(folder);
        s.tm.addTrack("A");
        auto* c = s.clip(0, 0, 0.5, 2.0); auto* small = s.clip(0, 0, 3.0, 0.2);
        expect(s.ready());
        const auto plain = look(s, "no marks");
        const auto corner = s.row(0).withLeft(s.x(1.4)).withRight(s.x(2.5)).withTop(s.row(0).getBottom() - 22);
        ClipStretch st; st.ratio = 1.25; st.source = c->getFile();
        c->setStretch(st); const auto stretched = look(s, "stretched"); onlyIn(plain, stretched, corner, "the ratio");
        ClipAra ara; ara.pluginId = "x"; c->setAra(ara); const auto both = look(s, "ara and stretched"); onlyIn(stretched, both, corner, "the ARA mark beside it");
        c->setStretch({}); const auto on = look(s, "ara"); ara.bypass = true; c->setAra(ara); onlyIn(on, look(s, "ara bypassed"), corner, "paler when bypassed");
        s.tv.setAraAnalysing({ { c->getFile().getFullPathName(), 0.42f } }); look(s, "ara analysing"); onlyIn(plain, s.shot(), corner, "the progress");
        s.tv.setAraAnalysing({ { c->getFile().getFullPathName(), -1.0f } }); look(s, "ara analysing without a number");
        c->setAra({}); small->setAra(ara); small->setStretch(st); look(s, "marks on a narrow clip");
        small->setAra({}); small->setStretch({}); expect(changed(plain, s.shot()).isEmpty());
    }

    void testGainLine()
    {
        beginTest("the gain line follows the clip gain and its points");
        DrawScene s(folder);
        s.tm.addTrack("A"); auto* c = s.clip(0, 0, 0.5, 2.0); expect(s.ready());
        const auto off = look(s, "gain off");
        s.settings.showClipGain = true; s.tv.setAppSettings(s.settings);
        const auto area = s.row(0).withLeft(s.x(0.5)).withRight(s.x(2.5) + 5).withX(s.x(0.5) - 5);
        const auto height = [&](double at)   // その時刻の線の高さ (オレンジの点の平均)
        {
            const auto with = s.shot(); s.settings.showClipGain = false; s.tv.setAppSettings(s.settings); const auto without = s.shot();
            s.settings.showClipGain = true; s.tv.setAppSettings(s.settings);
            double sum = 0; int n = 0;
            for (int y = s.row(0).getY(); y < s.row(0).getBottom(); ++y) if (with.getPixelAt(s.x(at), y) != without.getPixelAt(s.x(at), y)) { sum += y; ++n; }
            return n == 0 ? -1.0 : sum / n;
        };
        onlyIn(off, look(s, "gain flat"), area, "the line");
        const double mid = height(1.0); expectWithinAbsoluteError(mid, (double) s.row(0).getCentreY(), 2.0);
        c->setGain(juce::Decibels::decibelsToGain(6.0f)); look(s, "gain up"); expectWithinAbsoluteError(height(1.0), mid - 24.0, 3.0, "+6 dB is half way up");
        c->setGain(juce::Decibels::decibelsToGain(-30.0f)); look(s, "gain down"); expectWithinAbsoluteError(height(1.0), mid + 24.0, 3.0);
        c->setGain(1.0f); c->getGainPointsRW() = { { 0.5, 0.0f }, { 1.5, -60.0f } };
        look(s, "gain points"); expectWithinAbsoluteError(height(0.7), mid, 2.0, "flat before the first point"); expect(height(1.8) > mid + 10.0 && height(2.3) > mid + 40.0, "down, then stays down");
    }

    void testCrossfades()
    {
        beginTest("a crossfade shows an X inside the overlap");
        DrawScene s(folder);
        s.tm.addTrack("A"); s.tm.addTrack("B");
        auto* a = s.clip(0, 0, 0.5, 2.0); auto* b = s.clip(0, 0, 2.0, 2.0, 3.0, "b");
        expect(s.ready());
        const auto overlap = s.row(0).withLeft(s.x(2.0) - 3).withRight(s.x(2.5) + 3);
        const auto plain = look(s, "overlap only");
        a->setFadeOutSecs(0.5); b->setFadeInSecs(0.5);
        const auto cross = look(s, "crossfade"); onlyIn(plain, cross, overlap, "the X");
        s.click((float) s.x(2.25), (float) s.row(0).getCentreY()); const auto sel = look(s, "crossfade selected");
        expect(countIf(sel, overlap, orange) > 200 && countIf(cross, overlap, orange) == 0, "orange when selected");
        s.click(1100.0f, 600.0f);
        a->setFadeOutSecs(0.01); b->setFadeInSecs(0.01); s.settings.autoCrossfade = true; s.tv.setAppSettings(s.settings); look(s, "overlap with auto crossfade");
        s.settings.autoCrossfade = false; s.tv.setAppSettings(s.settings);
        auto* in = s.clip(1, 0, 1.0, 0.5); s.clip(1, 0, 0.5, 3.0, 4.0); in->setFadeInSecs(0.2); in->setFadeOutSecs(0.2); s.ready(); look(s, "one inside the other");
        a->setFadeOutSecs(0.5); b->setFadeInSecs(0.5); s.tv.setHorizontalZoom(4.0); look(s, "crossfade far away"); s.tv.setHorizontalZoom(900.0); look(s, "crossfade close");
    }

    void testTakes()
    {
        beginTest("takes: the unused parts are dimmed, a swipe shows where it goes");
        DrawScene s(folder);
        auto* t = s.tm.addTrack("A"); s.tm.addTrack("B");
        s.clip(0, 0, 1.0, 1.0, 0.5); s.clip(0, 1, 0.5, 3.0, 0.0); s.clip(0, 2, 0.5, 3.0, 0.0, "b"); t->setLanesCollapsed(false);
        expect(s.ready());
        s.tv.setHighlightUsedTakes(false); const auto off = look(s, "takes");
        s.tv.setHighlightUsedTakes(true); const auto on = look(s, "used take");
        onlyIn(off, on, s.row(0, 1).getUnion(s.row(0, 2)).withLeft(s.x(0.5) - 1).withRight(s.x(3.5) + 1), "only the takes");
        const auto darker = [&](int lane, double from, double to)   // 暗くなった点の割合
        {
            const auto r = s.row(0, lane).reduced(0, 3).withLeft(s.x(from) + 3).withRight(s.x(to) - 3);
            const auto sum = [](juce::Colour c) { return c.getRed() + c.getGreen() + c.getBlue(); };
            int n = 0;
            for (int y = r.getY(); y < r.getBottom(); ++y) for (int x = r.getX(); x < r.getRight(); ++x) if (sum(on.getPixelAt(x, y)) < sum(off.getPixelAt(x, y))) ++n;
            return n / (double) (r.getWidth() * r.getHeight());
        };
        expect(darker(1, 0.5, 1.0) > 0.9 && darker(1, 2.0, 3.5) > 0.9, "the unused parts of the used take are dimmed");
        expectEquals(darker(1, 1.0, 2.0), 0.0, "the used part is not");
        expect(darker(2, 0.5, 3.5) > 0.9, "a take that is not used is dimmed from end to end");
        t->setLanesCollapsed(true); s.tv.refresh(); look(s, "takes closed"); t->setLanesCollapsed(false); s.tv.refresh();
        s.tv.setSwipeCompEnabled(true);
        s.press((float) s.x(2.2), (float) s.row(0, 2).getCentreY()); s.drag((float) s.x(3.0), (float) s.row(0, 2).getCentreY());
        const auto swipe = look(s, "swiping");
        const auto part = [&](int lane) { return s.row(0, lane).withLeft(s.x(2.2) - 1).withRight(s.x(3.0) + 1); };
        onlyIn(on, swipe, part(0).getUnion(part(2)), "the swipe");
        expect(! changed(on.getClippedImage(part(0)), swipe.getClippedImage(part(0))).isEmpty() && ! changed(on.getClippedImage(part(2)), swipe.getClippedImage(part(2))).isEmpty(), "marked at both ends");
        expect(changed(on.getClippedImage(part(1).reduced(0, 3)), swipe.getClippedImage(part(1).reduced(0, 3))).isEmpty(), "not on the take between");
        s.release((float) s.x(3.0), (float) s.row(0, 2).getCentreY()); s.ready(); look(s, "swiped");
    }

    void testRecording()
    {
        beginTest("while recording: up to the playhead, without the hidden lead");
        DrawScene s(folder);
        auto* t = s.tm.addTrack("A"); auto* m = s.tm.addTrack("M"); m->setMidiTrack(true); s.clip(0, 0, 0.2, 0.5); expect(s.ready());
        const auto idle = look(s, "not recording");
        t->setRecArmed(true); look(s, "armed"); expect(countIf(s.shot(), s.row(0), red) == 0);
        t->startLiveRecording(1.0, 0.5);
        std::vector<float> loud(24000, 0.9f), quiet(48000 * 2, 0.1f);   // 先頭 0.5 秒 (大きい音) は出さない
        t->getLiveBuffer().pushSamples(loud.data(), (int) loud.size()); t->getLiveBuffer().pushSamples(quiet.data(), (int) quiet.size());
        s.tv.setSampleRate(48000.0); s.tv.setPlayheadPosition(2.5);
        const auto rec = look(s, "recording");
        const auto r = s.row(0).withLeft(s.x(1.0)).withRight(s.x(2.5));
        expect(countIf(rec, r.expanded(2, 0), red) > 300, "a red frame"); expect(countIf(rec, s.row(0).withLeft(s.x(2.5) + 4), red) == 0, "ends at the playhead");
        const auto bright = [&](juce::Rectangle<int> z) { return countIf(rec, z, [&](juce::Colour c) { return c.getBrightness() > 0.75f; }); };
        expect(bright(r.reduced(6, 0).withHeight(20)) == 0, "the loud lead is not shown");
        s.tv.setPlayheadPosition(3.5); look(s, "recording ahead of the data"); s.tv.setPlayheadPosition(1.0); look(s, "recording just begun");
        t->cancelLiveRecording(); t->setRecArmed(false); s.tv.setPlayheadPosition(0.0); expect(changed(idle, s.shot()).isEmpty(), "gone afterwards");
        s.tv.setMidiRecordingIndicator(true, 1.0); s.tv.setPlayheadPosition(2.0); const auto notArmed = look(s, "midi recording elsewhere");
        m->setRecArmed(true); const auto midi = look(s, "midi recording"); onlyIn(notArmed, midi, s.row(1), "on the armed MIDI track only");
        expect(countIf(midi, s.row(1).withLeft(s.x(1.0) - 1).withRight(s.x(2.0) - 2), red) > 200);
    }

    void testFolderAndMidi()
    {
        beginTest("folders show what is inside, MIDI clips show their notes");
        DrawScene s(folder);
        auto* f = s.tm.addTrack("F"); f->setFolderTrack(true);
        auto* a = s.tm.addTrack("A"); auto* m = s.tm.addTrack("M"); m->setMidiTrack(true); s.tm.addTrack("Z");
        a->setFolderParent(f); m->setFolderParent(f); f->setFolderOpen(true);
        s.clip(1, 0, 0.5, 1.0); auto* c = m->addMidiClip(2.0, 2.0); c->setName("song");
        for (int i = 0; i < 8; ++i)
        {
            c->getSequence().addEvent(juce::MidiMessage::noteOn(1, 60 + i, (juce::uint8) 90), i * 0.25); c->getSequence().addEvent(juce::MidiMessage::noteOff(1, 60 + i), i * 0.25 + 0.2);
        }
        c->getSequence().updateMatchedPairs();
        expect(s.ready());
        const auto open = look(s, "folder open");
        const auto bare = open.getPixelAt(s.x(1.8), s.row(0).getCentreY());
        for (auto [at, there] : { std::pair<double, bool> { 0.4, false }, { 1.0, true }, { 1.8, false }, { 3.0, true }, { 4.3, false } })
            expect((open.getPixelAt(s.x(at), s.row(0).getCentreY()) != bare) == there, "the summary at " + juce::String(at));
        const auto body = s.row(2).withLeft(s.x(2.0) + 3).withRight(s.x(4.0) - 3).withTrimmedTop(20).withTrimmedBottom(3);
        const auto notesIn = [&](juce::Rectangle<int> r) { return countIf(open, r, [](juce::Colour p) { return p.getBrightness() > 0.8f; }); };
        const int half = body.getHeight() / 2;
        expect(notesIn(body.withWidth(120).withTrimmedTop(half)) > 100 && notesIn(body.withWidth(120).withHeight(half - 8)) == 0, "low notes first, at the bottom");
        s.click((float) s.x(3.0), (float) s.row(2).getCentreY()); onlyIn(open, look(s, "midi selected"), s.row(2).withLeft(s.x(2.0) - 1).withRight(s.x(4.0) + 1), "the selected MIDI clip");
        s.click(1100.0f, 650.0f); m->setCustomHeight(34); s.tv.refresh(); look(s, "midi low row"); m->setCustomHeight(100);
        f->setFolderOpen(false); s.tv.refresh(); const auto closed = look(s, "folder closed");
        expect(changed(open.getClippedImage(s.row(0).reduced(0, 2)), closed.getClippedImage(s.row(0).reduced(0, 2))).isEmpty(), "the summary stays when closed");
    }

    void testSelectionRange()
    {
        beginTest("the selected range covers exactly the selected rows");
        DrawScene s(folder);
        for (int i = 0; i < 3; ++i) s.tm.addTrack("T"); 
        s.clip(0, 0, 0.5, 3.0); s.clip(0, 1, 0.5, 3.0); s.clip(1, 0, 0.5, 3.0); s.tm.getTrack(0)->setLanesCollapsed(false); expect(s.ready());
        const auto none = look(s, "no range");
        const auto r = [&](juce::Rectangle<int> rows) { return rows.withLeft(s.x(1.0) - 1).withRight(s.x(2.0) + 1); };
        s.tv.setSelectionRange(1.0, 2.0, true); look(s, "range on everything");
        s.tv.setSelectionFocus(0, 1); auto img = look(s, "range on a take"); onlyIn(none, img, r(s.row(0, 1)), "one row"); expectEquals(changed(none, img).getHeight(), s.row(0, 1).getHeight());
        s.tv.setSelectionRange(1.0, 2.0, false); look(s, "range inactive");
        s.tv.setSelectionRange(0.0, 0.0, false);
        s.settings.toolMode = ToolMode::Selection; s.tv.setAppSettings(s.settings);
        s.press((float) s.x(1.0), (float) s.row(0, 1).getCentreY()); s.drag((float) s.x(2.0), (float) s.row(1).getCentreY()); s.release((float) s.x(2.0), (float) s.row(1).getCentreY());
        img = look(s, "range over rows"); const auto rows = s.row(0, 1).getUnion(s.row(1)); onlyIn(none, img, rows, "from the take to the next track"); expect(changed(none.getClippedImage(s.row(1)), img.getClippedImage(s.row(1))).getWidth() <= 202); expectEquals(changed(none, img).getHeight(), rows.getHeight());
        s.tv.setPlayheadPosition(1.5); look(s, "range and playhead");
    }

    void testWaveImages()
    {
        beginTest("kept wave images look the same as fresh ones");
        for (const bool close : { false, true })
        {
            DrawScene s(folder);
            s.tm.addTrack("A"); auto* c = s.clip(0, 0, 0.0, 30.0); s.clip(0, 0, 32.0, 1.0); expect(s.ready());
            const double ppb = close ? 400.0 : 60.0; s.tv.setHorizontalZoom(ppb);   // 400 = 1 枚に収まらない長さ (見えている帯だけを持つ)
            const juce::String n = close ? "close " : "far ";
            // 残っていた画像を使った絵と、作り直した絵を比べる
            const auto same = [&](const juce::String& what)
            {
                const auto kept = look(s, n + what); s.forgetWaveImages(); const auto fresh = s.shot();
                const auto d = changed(kept, fresh, 40);
                expect(d.isEmpty(), n + what + " differs at " + d.toString());
                return fresh;
            };
            const auto first = same("start");
            s.shot(); c->setStartPosition(0.4); same("moved");
            s.shot(); c->setStartPosition(0.0); c->setDuration(1.0); const auto cut = same("right end cut");
            const auto gone = s.row(0).withLeft((int) (1.0 * ppb * 2) + 3).withRight(1000).reduced(0, 3);
            expect(countIf(cut, gone, [](juce::Colour p) { return p.getBrightness() > 0.5f; }) == 0, "nothing left of the cut part");
            c->setDuration(30.0); s.shot(); c->setFileOffset(2.0); c->setStartPosition(0.2); same("left end cut");
            c->setFileOffset(0.0); c->setStartPosition(0.0); s.shot(); c->setGain(0.3f); same("quieter"); c->setGain(1.0f);
            s.shot(); c->setColour(juce::Colours::orange); same("another colour"); c->restoreColour(c->getColour(), false);
            s.shot(); s.tv.setBpm(100.0); same("another tempo"); s.tv.setBpm(120.0);
            s.shot(); juce::MouseWheelDetails w {}; w.deltaX = -0.3f; const auto at = s.event({ 500.0f, (float) s.row(0).getCentreY() }, 0);
            s.comp.mouseWheelMove(at, w); s.comp.mouseWheelMove(at, w); look(s, n + "while scrolling");
            juce::MessageManager::getInstance()->runDispatchLoopUntil(250); expect(s.tv.getScrollX() > 0.0); same("scrolled");
            w = {}; w.deltaY = 0.2f; s.comp.mouseWheelMove(s.event({ 500.0f, (float) s.row(0).getCentreY() }, Mods::commandModifier), w); look(s, n + "while zooming");
            juce::MessageManager::getInstance()->runDispatchLoopUntil(250); same("zoomed");
            expect(! changed(first, s.shot()).isEmpty());
        }
    }

    void testStretchPreview()
    {
        beginTest("stretching: the preview shows the new length");
        DrawScene s(folder);
        s.tm.addTrack("A"); s.clip(0, 0, 1.0, 2.0); expect(s.ready()); s.tv.setTimeStretchEnabled(true);
        const auto before = look(s, "before stretching"); const auto r = s.row(0);
        s.press((float) s.x(3.0) - 3.0f, (float) r.getBottom() - 5.0f); s.drag((float) s.x(4.0) - 3.0f, (float) r.getBottom() - 5.0f);
        const auto longer = look(s, "stretching longer"); const auto d = changed(before, longer);
        expect(r.contains(d) && std::abs(d.getRight() - s.x(4.0)) <= 2, "up to the mouse: " + d.toString());
        s.drag((float) s.x(2.2) - 3.0f, (float) r.getBottom() - 5.0f); look(s, "stretching shorter");
        s.tv.abortMouseDragForExternalEdit(); look(s, "stretch given up");
    }
};

static TimelineDrawTests timelineDraw1 { 1 }, timelineDraw2 { 2 }, timelineDraw3 { 3 }, timelineDraw4 { 4 };
