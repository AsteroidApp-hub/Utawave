// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 内蔵エフェクトの画面のテスト。どのエフェクトも同じやり方で確かめる (足したエフェクトも自動で対象になる):
//   ・つまみ / プリセット / グラフの操作が、音の値にそのまま伝わり、範囲を外れない
//   ・グラフをクリックしただけ (手ぶれを含む) では値が動かない
//   ・保存して読み直した値を、新しく開いた画面が同じに見せる
// エフェクトごとの部品 (EQ の点・コンプの自動ゲイン・ディレイの同期など) は後半で見る。

#include <JuceHeader.h>
#include <cmath>
#include <set>
#include "../Source/Audio/builtin/BuiltInFactory.h"
#include "../Source/Audio/builtin/BuiltInEQ.h"
#include "../Source/Audio/builtin/BuiltInCompressor.h"
#include "../Source/Audio/builtin/BuiltInDeEsser.h"
#include "../Source/Audio/builtin/BuiltInGate.h"
#include "../Source/Audio/builtin/BuiltInMaximizer.h"
#include "../Source/Audio/builtin/BuiltInDelay.h"
#include "../Source/UI/BuiltInEQEditor.h"
#include "../Source/UI/EffectEditor.h"
#include "../Source/Localisation.h"

class EffectEditorTests : public juce::UnitTest
{
public:
    EffectEditorTests() : juce::UnitTest("Effect editors") {}

    void runTest() override
    {
        for (auto* id : { "utawave.eq", "utawave.comp", "utawave.deesser", "utawave.gate", "utawave.maximizer", "utawave.delay", "utawave.reverb", "utawave.kerovoice" })
        {
            beginTest(juce::String(id) + ": knobs");             testKnobs(id);
            beginTest(juce::String(id) + ": presets");           testPresets(id);
            beginTest(juce::String(id) + ": the graph");         testGraph(id);
            beginTest(juce::String(id) + ": while sound plays"); testRunning(id);
            beginTest(juce::String(id) + ": the picture");       testPicture(id);
        }
        testEQ();
        testCompressorAndGate();
        testFrequencyAndCeiling();
        testDelay();
    }

private:
    using MK = juce::ModifierKeys;

    // エフェクト 1 つとその画面
    struct Open
    {
        std::unique_ptr<BuiltInEffect> fx;
        std::unique_ptr<juce::AudioProcessorEditor> editor;
        explicit Open(const juce::String& id) : fx(BuiltInFactory::create(id)) { fx->setPlayConfigDetails(2, 2, 48000.0, 512); fx->prepareToPlay(48000.0, 512); editor.reset(fx->createEditorIfNeeded()); }
        ~Open() { close(); }
        void close() { if (editor != nullptr) { fx->editorBeingDeleted(editor.get()); editor.reset(); } }
        BuiltInEffect& operator*() { return *fx; }

        template <typename T> std::vector<T*> parts()
        {
            std::vector<T*> v;
            for (auto* c : editor->getChildren()) if (auto* t = dynamic_cast<T*>(c)) v.push_back(t);
            return v;
        }
        juce::Button* button(const juce::String& text) { for (auto* b : parts<juce::Button>()) if (b->getButtonText() == text) return b; return nullptr; }
        juce::ComboBox* presets() { const auto v = parts<juce::ComboBox>(); return v.empty() ? nullptr : v[0]; }
        // 翻訳や配置に依存せず、表示中のパラメーターを特定する。
        juce::Slider* knob(int param)
        {
            for (auto* s : parts<juce::Slider>())
                if (s->getComponentID() == fx->getParamInfo(param).id) return s;
            return nullptr;
        }
        std::vector<float> values() const { std::vector<float> v; for (int i = 0; i < fx->getParamCount(); ++i) v.push_back(fx->getP(i)); return v; }

        juce::MouseEvent mouse(juce::Point<float> at, juce::Point<float> down, bool pressed)
        {
            const auto now = juce::Time::getCurrentTime();
            return { juce::Desktop::getInstance().getMainMouseSource(), at, pressed ? MK(MK::leftButtonModifier) : MK(), juce::MouseInputSource::defaultPressure,
                     0, 0, 0, 0, editor.get(), editor.get(), now, down, now, 1, at != down };
        }
        void drag(juce::Point<float> a, juce::Point<float> b, int steps = 5)
        {
            juce::Component& c = *editor;
            c.mouseMove(mouse(a, a, false)); c.mouseDown(mouse(a, a, true));
            for (int i = 1; i <= steps; ++i) c.mouseDrag(mouse(a + (b - a) * ((float) i / (float) steps), a, true));
            c.mouseUp(mouse(b, a, true));
        }
        juce::Image picture() { return editor->createComponentSnapshot(editor->getLocalBounds()); }
    };
    // 画面の更新 (30Hz のタイマー) が確実に 1 回以上済むまで待つ。時間だけで待つと、遅い/混んだマシンでは
    // 更新が 1 度も来ないまま進んでしまう。後から始めた 40ms のタイマーが 2 回来れば、先のものは済んでいる
    static void tick(int ms = 90)
    {
        struct Beat : juce::Timer { int count = 0; void timerCallback() override { ++count; } } beat;
        beat.startTimer(40);
        const auto start = juce::Time::getMillisecondCounter();
        do juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
        while ((beat.count < 2 || juce::Time::getMillisecondCounter() - start < (juce::uint32) ms)
               && juce::Time::getMillisecondCounter() - start < 10000);
    }

    void expectNear(float got, float want, float tolerance, const juce::String& what) { expectWithinAbsoluteError(got, want, tolerance, what); }

    void testKnobs(const juce::String& id)
    {
        Open o(id); auto& fx = *o;
        const auto knobs = o.parts<juce::Slider>();
        expectEquals(o.editor->getWidth(), 660);
        expectEquals(o.editor->getHeight(), 400);
        for (auto* k : knobs)
        {
            bool labelled = false;
            for (auto* l : o.parts<juce::Label>())
                if (l->getBounds().getCentreX() == k->getBounds().getCentreX()
                    && l->getBottom() == k->getY() && l->getText().isNotEmpty()) labelled = true;
            expect(labelled, "label above the knob");
        }
        int found = 0;
        for (int p = 0; p < fx.getParamCount(); ++p)
        {
            auto* k = o.knob(p);
            if (k == nullptr) continue;
            ++found;
            const auto& pi = fx.getParamInfo(p);
            const juce::String what(pi.id);
            expectNear((float) k->getValue(), fx.getP(p), (float) k->getInterval(), what + ": shows the value");
            expectEquals((float) k->getMinimum(), pi.minV, what); expectEquals((float) k->getMaximum(), pi.maxV, what);
            for (double prop : { 0.0, 0.25, 0.5, 1.0 })
            {
                const auto others = o.values();
                const auto edits = fx.getEditCount();
                const double v = k->proportionOfLengthToValue(prop);
                k->setValue(v, juce::sendNotificationSync);
                expectNear(fx.getP(p), (float) v, (float) k->getInterval(), what + ": the sound follows the knob");
                expect(others[(size_t) p] == fx.getP(p) || fx.getEditCount() == edits + 1, what + ": counted as one edit");
                for (int q = 0; q < fx.getParamCount(); ++q) expect(q == p || fx.getP(q) == others[(size_t) q], what + ": nothing else moves");
            }
            const float mid = 0.5f * (pi.minV + pi.maxV);
            fx.setP(p, mid);
            tick(60);
            expectNear((float) k->getValue(), mid, (float) k->getInterval(), what + ": the knob follows the sound");
            expect(k->getTextFromValue(k->getValue()).isNotEmpty());
        }
        expectEquals(found, (int) knobs.size(), "every knob belongs to a value");
        // 画面に出ていない部品が無い
        for (auto* c : o.editor->getChildren())
            if (c->isVisible()) expect(o.editor->getLocalBounds().contains(c->getBounds()) && ! c->getBounds().isEmpty(), "inside the window: " + c->getName());
    }

    void testPresets(const juce::String& id)
    {
        Open o(id); auto& fx = *o;
        const auto& list = fx.getPresets();
        auto* box = o.presets();
        if (list.empty()) { expect(box == nullptr, "no empty list"); return; }
        expect(box != nullptr); if (box == nullptr) return;
        expectEquals(box->getNumItems(), (int) list.size());
        std::set<juce::String> names;
        for (int i = 0; i < (int) list.size(); ++i)
        {
            names.insert(box->getItemText(i));
            expectEquals((int) list[(size_t) i].values.size(), fx.getParamCount(), "a value for everything");
            box->setSelectedItemIndex(i, juce::sendNotificationSync);
            for (int p = 0; p < fx.getParamCount(); ++p)
            {
                expectEquals(fx.getP(p), list[(size_t) i].values[(size_t) p], box->getItemText(i) + " " + fx.getParamInfo(p).id);
                if (auto* k = o.knob(p)) expectNear((float) k->getValue(), fx.getP(p), (float) k->getInterval() + 1.0e-4f, "the knob too");
            }
            // 保存して読み直し、新しく開いた画面
            juce::MemoryBlock state;
            fx.getStateInformation(state);
            Open again(id);
            (*again).setStateInformation(state.getData(), (int) state.getSize());
            expect((*again).getEditCount() == 0, "loading is not an edit");
            tick(50);
            for (int p = 0; p < fx.getParamCount(); ++p)
            {
                expectNear((*again).getP(p), fx.getP(p), 1.0e-4f, "saved");
                if (auto* k = again.knob(p)) expectNear((float) k->getValue(), fx.getP(p), (float) k->getInterval() + 1.0e-4f, "shown");
            }
        }
        expectEquals((int) names.size(), (int) list.size(), "names differ");
        // つまみを動かしたら、もうそのプリセットではない → 選び直せる
        if (auto knobs = o.parts<juce::Slider>(); ! knobs.empty())
        {
            const auto want = o.values();
            knobs[0]->setValue(knobs[0]->getValue() > knobs[0]->getMinimum() ? knobs[0]->getMinimum() : knobs[0]->getMaximum(), juce::sendNotificationSync);
            expectEquals(box->getSelectedId(), 0, "nothing is chosen any more");
            box->setSelectedItemIndex((int) list.size() - 1, juce::sendNotificationSync);
            expect(o.values() == want, "chosen again");
        }
    }

    void testGraph(const juce::String& id)
    {
        Open o(id); auto& fx = *o;
        const bool jumps = id == "utawave.deesser" || id == "utawave.maximizer";   // 押した所へ移る画面
        const auto before = o.values();
        const auto edits = fx.getEditCount();
        const int w = o.editor->getWidth(), h = o.editor->getHeight();
        if (! jumps)
        {
            for (int y = 4; y < h; y += 9)
                for (int x = 4; x < w; x += 9) { const juce::Point<float> at((float) x, (float) y); o.drag(at, at + juce::Point<float>(1.0f, -1.0f), 2); }
            expect(o.values() == before && fx.getEditCount() == edits, "a click changes nothing");
        }
        // どこからどこへ動かしても範囲の中
        juce::Random r(7);
        for (int i = 0; i < 400; ++i)
            o.drag({ r.nextFloat() * (float) w, r.nextFloat() * (float) h }, { (r.nextFloat() * 1.6f - 0.3f) * (float) w, (r.nextFloat() * 1.6f - 0.3f) * (float) h });
        for (int p = 0; p < fx.getParamCount(); ++p)
        {
            const auto& pi = fx.getParamInfo(p);
            expect(std::isfinite(fx.getP(p)) && fx.getP(p) >= pi.minV && fx.getP(p) <= pi.maxV, juce::String(pi.id) + " " + juce::String(fx.getP(p)));
        }
        expect(o.picture().isValid());
    }

    static void play(BuiltInEffect& fx, float level, int blocks = 40)
    {
        juce::MidiBuffer midi;
        for (int n = 0; n < blocks; ++n)
        {
            juce::AudioBuffer<float> b(2, 512);
            for (int i = 0; i < 512; ++i) { const float v = level * (float) std::sin((n * 512 + i) * 0.13); b.setSample(0, i, v); b.setSample(1, i, v); }
            fx.processBlock(b, midi);
        }
    }

    void testRunning(const juce::String& id)
    {
        Open o(id); auto& fx = *o;
        tick(60);
        const auto quiet = o.picture();
        play(fx, 0.7f); tick(100); play(fx, 0.7f); tick(60);
        const auto loud = o.picture();
        if (const auto dir = juce::SystemStats::getEnvironmentVariable("UTAWAVE_EFFECT_SNAPSHOTS", {}); dir.isNotEmpty())
        {
            juce::FileOutputStream stream(juce::File(dir).getChildFile(id + ".png"));
            expect(stream.openedOk() && stream.setPosition(0) && stream.truncate().wasOk()
                   && juce::PNGImageFormat().writeImageToStream(loud, stream));
        }
        expect(quiet.getBounds() == loud.getBounds() && quiet.getWidth() == o.editor->getWidth());
        int different = 0;
        for (int y = 0; y < quiet.getHeight(); y += 2)
            for (int x = 0; x < quiet.getWidth(); x += 2) different += quiet.getPixelAt(x, y) != loud.getPixelAt(x, y);
        expect(different > 30, "the meters or the spectrum move: " + juce::String(different));
        // 音が流れている間に画面を閉じて、また開く
        o.close(); play(fx, 0.7f, 4); o.editor.reset(fx.createEditorIfNeeded()); play(fx, 0.7f, 4); tick(40);
        expect(o.picture().isValid());
    }

    // 同じ状態なら、いつも同じ絵になる。UTAWAVE_EFFECT_TRACE にファイル名を入れると、絵の指紋を書き出す (整理の前後の比較用)
    void testPicture(const juce::String& id)
    {
        juce::StringArray first;
        for (int pass = 0; pass < 2; ++pass)
        {
            juce::StringArray marks;
            const auto note = [&](Open& o, const juce::String& state)
            {
                const auto img = o.picture().convertedToFormat(juce::Image::ARGB);
                juce::Image::BitmapData px(img, juce::Image::BitmapData::readOnly);
                juce::uint64 h = 1469598103934665603ull;
                for (int y = 0; y < img.getHeight(); ++y)
                    for (int x = 0; x < img.getWidth(); ++x) h = (h ^ px.getPixelColour(x, y).getARGB()) * 1099511628211ull;
                marks.add(id + " " + state + " " + juce::String(img.getWidth()) + "x" + juce::String(img.getHeight()) + " " + juce::String::toHexString((juce::int64) h));
            };
            const int presets = (int) BuiltInFactory::create(id)->getPresets().size();
            for (int i = 0; i < juce::jmax(1, presets); ++i)
            {
                Open o(id); auto& fx = *o;
                // タイマーを待たずに自分で進める (進んだ回数で絵が変わるため)
                auto* clock = (juce::Timer*) dynamic_cast<EffectEditor*>(o.editor.get());
                const auto step = [&](int n) { for (int k = 0; k < n; ++k) clock->timerCallback(); };
                fx.applyPreset(i);
                step(1); note(o, "preset " + juce::String(i));
                for (float level : { 0.9f, 0.2f, 0.004f })
                {
                    play(fx, level, 30); step(4); note(o, "level " + juce::String(level, 3));
                }
                juce::Random r(i + 11);
                for (int n = 0; n < 6; ++n)
                {
                    for (int p = 0; p < fx.getParamCount(); ++p)
                        fx.setP(p, juce::jmap(n == 0 ? 0.0f : n == 1 ? 1.0f : r.nextFloat(), fx.getParamInfo(p).minV, fx.getParamInfo(p).maxV));
                    o.editor->resized();
                    play(fx, 0.5f, 4); step(2); note(o, "values " + juce::String(n));
                }
                o.editor->setSize(o.editor->getWidth() + 90, o.editor->getHeight() + 60); step(1); note(o, "larger");
                for (int n = 0; n < 40; ++n)   // 掴んで動かした後の値と絵
                {
                    const auto at = [&](float over) { return juce::Point<float>((r.nextFloat() * (1.0f + over) - over * 0.5f) * (float) o.editor->getWidth(), (r.nextFloat() * (1.0f + over) - over * 0.5f) * (float) o.editor->getHeight()); };
                    const auto a = at(0.0f); o.drag(a, at(0.4f), 3);
                }
                juce::String values;
                for (float v : o.values()) values << " " << juce::String(v, 5);
                step(1); note(o, "dragged" + values);
            }
            if (pass == 0) first = marks; else expect(first == marks, "the same picture every time");
        }
        if (const auto file = juce::SystemStats::getEnvironmentVariable("UTAWAVE_EFFECT_TRACE", {}); file.isNotEmpty())
            juce::File(file).appendText(first.joinIntoString("\n") + "\n");
    }

    // EQ: 点を動かす・ホイール・ボタン
    void testEQ()
    {
        struct Band { int hz, db, q; };
        const Band bands[] { { BuiltInEQ::HpfHz, -1, -1 }, { BuiltInEQ::LowHz, BuiltInEQ::LowDb, BuiltInEQ::LowQ }, { BuiltInEQ::LoMidHz, BuiltInEQ::LoMidDb, BuiltInEQ::LoMidQ },
                             { BuiltInEQ::MidHz, BuiltInEQ::MidDb, BuiltInEQ::MidQ }, { BuiltInEQ::HiMidHz, BuiltInEQ::HiMidDb, BuiltInEQ::HiMidQ }, { BuiltInEQ::AirHz, BuiltInEQ::AirDb, -1 } };
        Open o("utawave.eq"); auto& fx = *o;
        beginTest("EQ: band selectors expose only the corresponding knobs");
        for (const auto& band : bands)
        {
            auto* button = o.button(tr(fx.getParamInfo(band.db < 0 ? band.hz : band.db).label));
            expect(button != nullptr);
            if (! button) continue;
            const auto before = o.values();
            button->onClick();
            expect(button->getToggleState() && o.values() == before);
            expectEquals((int) o.parts<juce::Slider>().size(), 1 + (band.db >= 0) + (band.q >= 0));
            for (int param : { band.hz, band.db, band.q })
                if (param >= 0) expect(o.knob(param) != nullptr);
        }
        const auto graph = panel(o).reduced(16.0f, 12.0f);
        const auto where = [&](const Band& b)
        {
            return juce::Point<float>(graph.getX() + graph.getWidth() * std::log(fx.getP(b.hz) / 20.0f) / std::log(1000.0f),
                                      graph.getCentreY() - (b.db >= 0 ? fx.getP(b.db) : 0.0f) / 36.0f * graph.getHeight());
        };
        const auto flat = [&] { fx.applyPreset(0); fx.setP(BuiltInEQ::HpfHz, 60.0f); };

        beginTest("EQ: every point goes where the mouse goes");
        for (auto& b : bands)
        {
            flat();
            const auto others = o.values();
            const auto at = where(b);
            o.drag(at + juce::Point<float>(4.0f, 3.0f), at + juce::Point<float>(4.0f + 58.0f, 3.0f - 40.0f));
            expectNear(fx.getP(b.hz) / others[(size_t) b.hz], std::pow(1000.0f, 58.0f / graph.getWidth()), 0.01f, "frequency");
            if (b.db >= 0) expectNear(fx.getP(b.db), 40.0f * 36.0f / graph.getHeight(), 0.05f, "gain");
            for (int p = 0; p < fx.getParamCount(); ++p) expect(p == b.hz || p == b.db || fx.getP(p) == others[(size_t) p], "the other points stay");
            if (b.db >= 0)
            {
                auto now = where(b);
                o.drag(now, { now.x, graph.getY() - 50.0f });
                expectEquals(fx.getP(b.db), 12.0f, "upper limit");
                now = where(b);
                o.drag(now, { now.x, graph.getBottom() + 50.0f }); expectEquals(fx.getP(b.db), -12.0f, "stops at the limit");
            }
        }

        beginTest("EQ: the curve is what is heard");
        flat(); fx.setP(BuiltInEQ::MidDb, 9.0f); fx.setP(BuiltInEQ::MidHz, 1000.0f);
        const double freqs[] { 1000.0, 15000.0 }; double db[2];
        dynamic_cast<BuiltInEQ&>(fx).getMagnitudeResponse(freqs, db, 2);
        expectNear((float) db[0], 9.0f, 0.1f, "at the point"); expectNear((float) db[1], 0.0f, 0.3f, "far from it");

        beginTest("EQ: the wheel changes how wide a point is");
        for (auto& b : bands)
        {
            flat();
            const auto others = o.values();
            juce::MouseWheelDetails w; w.deltaX = 0.0f; w.deltaY = 0.25f; w.isReversed = w.isSmooth = w.isInertial = false;
            juce::Component& c = *o.editor;
            c.mouseWheelMove(o.mouse(where(b), where(b), false), w);
            if (b.q < 0) { expect(o.values() == others, "no width"); continue; }
            expectNear(fx.getP(b.q), others[(size_t) b.q] * std::exp(0.4f), 0.01f, "narrower");
            for (int i = 0; i < 40; ++i) c.mouseWheelMove(o.mouse(where(b), where(b), false), w);
            expectEquals(fx.getP(b.q), 8.0f, "stops at the limit");
            w.deltaY = -5.0f; c.mouseWheelMove(o.mouse(where(b), where(b), false), w);
            expectEquals(fx.getP(b.q), 0.3f, "and at the other");
        }

        beginTest("EQ: reset, and the choice of preset after dragging");
        o.presets()->setSelectedItemIndex(1, juce::sendNotificationSync);
        const auto low = where(bands[1]);
        o.drag(low, low + juce::Point<float>(20.0f, 20.0f));
        expectEquals(o.presets()->getSelectedId(), 0, "no longer that preset");
        o.button(tr(u8"リセット"))->onClick();
        for (int p = 0; p < fx.getParamCount(); ++p) expectEquals(fx.getP(p), fx.getPresets()[0].values[(size_t) p]);
        expectEquals(o.presets()->getSelectedItemIndex(), 0);

        beginTest("EQ: the spectrum can be switched off");
        play(fx, 0.7f); tick(80); const auto on = o.picture();
        auto* spectrum = o.button(tr(u8"スペクトラム")); expect(spectrum != nullptr && spectrum->getToggleState());
        spectrum->setToggleState(false, juce::sendNotificationSync); spectrum->onClick(); tick(60);
        const auto off = o.picture(); play(fx, 0.7f); tick(80); const auto still = o.picture();
        int a = 0, b = 0;
        for (int y = (int) graph.getY(); y < (int) graph.getBottom(); y += 3) for (int x = (int) graph.getX(); x < (int) graph.getRight(); x += 3) { a += on.getPixelAt(x, y) != off.getPixelAt(x, y); b += off.getPixelAt(x, y) != still.getPixelAt(x, y); }
        expect(a > 100 && b == 0, "gone, and stays gone: " + juce::String(a) + " " + juce::String(b));
    }

    // グラフの上の丸を探して掴む: 掴めたら値が動く。動いた値だけを返す
    std::set<int> grab(Open& o, juce::Point<float> at, juce::Point<float> by)
    {
        const auto before = o.values();
        o.drag(at, at + by);
        std::set<int> moved;
        for (int p = 0; p < (*o).getParamCount(); ++p) if ((*o).getP(p) != before[(size_t) p]) moved.insert(p);
        return moved;
    }
    static juce::Rectangle<float> panel(Open& o)
    {
        return o.editor->getLocalBounds().reduced(18, 0).withTrimmedTop(62).withTrimmedBottom(136).toFloat();
    }

    static juce::Rectangle<float> graphOf(Open& o, float meters)
    {
        return panel(o).withTrimmedRight(meters).reduced(14.0f).withTrimmedLeft(22.0f).withTrimmedBottom(12.0f);
    }

    void testCompressorAndGate()
    {
        beginTest("compressor: threshold and ratio on the curve");
        {
            Open o("utawave.comp"); auto& fx = *o; const auto c = graphOf(o, 156.0f);
            using C = BuiltInCompressor;
            const auto x = [&](float db) { return c.getX() + (db + 60.0f) / 60.0f * c.getWidth(); };
            const auto y = [&](float db) { return c.getBottom() - (db + 60.0f) / 60.0f * c.getHeight(); };
            fx.setP(C::ThresholdDb, -30.0f); fx.setP(C::Ratio, 2.0f); fx.setP(C::MakeupDb, 0.0f);
            const auto moved = grab(o, { x(-30.0f), y(-30.7f) }, { x(-20.0f) - x(-30.0f), 40.0f });
            expect(moved == std::set<int> { C::ThresholdDb }, "only the threshold"); expectNear(fx.getP(C::ThresholdDb), -20.0f, 0.3f, "follows the mouse");
            // 0 dB の入力が -10 dB で出る点を -15 dB へ = 20 dB 超えた分が 5 dB = 4:1
            const auto ratio = grab(o, { x(0.0f), y(-10.0f) }, { 0.0f, y(-15.0f) - y(-10.0f) });
            expect(ratio == std::set<int> { C::Ratio }, "only the ratio"); expectNear(fx.getP(C::Ratio), 4.0f, 0.25f, "follows the mouse");
            expect(grab(o, { x(-45.0f), y(-10.0f) }, { 30.0f, 30.0f }).empty(), "nothing to grab here");

            beginTest("compressor: auto gain");
            auto* b = o.button(tr(u8"オートゲイン")); expect(b != nullptr && o.knob(C::MakeupDb)->isEnabled());
            b->setToggleState(true, juce::dontSendNotification); b->onClick();
            expect(fx.getP(C::AutoGain) == 1.0f && ! o.knob(C::MakeupDb)->isEnabled(), "the knob has no effect, so it is off");
            expectGreaterThan(dynamic_cast<C&>(fx).currentMakeupDb(), 1.0f);
            o.presets()->setSelectedItemIndex(1, juce::sendNotificationSync); tick(60);
            expect(! b->getToggleState() && o.knob(C::MakeupDb)->isEnabled(), "a preset switches it off");
        }
        beginTest("gate: threshold and range on the curve");
        {
            Open o("utawave.gate"); auto& fx = *o; const auto c = graphOf(o, 124.0f);
            using G = BuiltInGate;
            const auto x = [&](float db) { return c.getX() + (db + 80.0f) / 80.0f * c.getWidth(); };
            const auto y = [&](float db) { return c.getBottom() - (db + 80.0f) / 80.0f * c.getHeight(); };
            fx.setP(G::ThresholdDb, -30.0f); fx.setP(G::RangeDb, 40.0f);
            expect(grab(o, { x(-30.0f), y(-30.0f) }, { x(-40.0f) - x(-30.0f), 0.0f }) == std::set<int> { G::ThresholdDb }); expectNear(fx.getP(G::ThresholdDb), -40.0f, 0.4f, "threshold");
            expect(grab(o, { x(-40.0f), y(-80.0f) }, { 0.0f, y(-60.0f) - y(-80.0f) }) == std::set<int> { G::RangeDb }); expectNear(fx.getP(G::RangeDb), 20.0f, 0.4f, "range");
        }
    }

    void testFrequencyAndCeiling()
    {
        beginTest("de-esser: the frequency goes where the mouse goes");
        {
            Open o("utawave.deesser"); auto& fx = *o;
            const auto p = EffectGraph::plotArea(panel(o));
            const auto x = [&](float hz) { return p.getX() + std::log(hz / 20.0f) / std::log(1000.0f) * p.getWidth(); };
            expect(grab(o, { x(4000.0f), p.getCentreY() }, { x(9000.0f) - x(4000.0f), 20.0f }) == std::set<int> { BuiltInDeEsser::FreqHz });
            expectNear(fx.getP(BuiltInDeEsser::FreqHz), 9000.0f, 60.0f, "frequency");
            grab(o, { x(4000.0f), p.getCentreY() }, { -400.0f, 0.0f }); expectEquals(fx.getP(BuiltInDeEsser::FreqHz), 1500.0f, "the lowest");
        }
        beginTest("maximizer: the ceiling goes where the mouse goes");
        {
            Open o("utawave.maximizer"); auto& fx = *o;
            const auto c = panel(o).withTrimmedRight(156.0f).reduced(8.0f);
            const auto y = [&](float db) { return c.getBottom() - (db + 48.0f) / 54.0f * c.getHeight(); };
            expect(grab(o, { c.getCentreX(), y(-1.0f) }, { 0.0f, y(-6.0f) - y(-1.0f) }) == std::set<int> { BuiltInMaximizer::CeilingDb });
            expectNear(fx.getP(BuiltInMaximizer::CeilingDb), -6.0f, 0.3f, "ceiling");
            grab(o, { c.getCentreX(), y(-1.0f) }, { 0.0f, 300.0f }); expectEquals(fx.getP(BuiltInMaximizer::CeilingDb), -12.0f, "the lowest");
        }
    }

    void testDelay()
    {
        beginTest("delay: in time with the song, or by the knob");
        Open o("utawave.delay"); auto& fx = *o;
        using D = BuiltInDelay;
        auto* sync = o.button("SYNC"); auto* ping = o.button("PING-PONG");
        const auto toggle = [](juce::Button* b) { b->setToggleState(! b->getToggleState(), juce::dontSendNotification); b->onClick(); };
        expect(sync->getToggleState() && ! o.knob(D::TimeMs)->isEnabled(), "in time at first");
        for (int i = 0; i < D::numDivisions(); ++i)
        {
            auto* b = o.button(D::divisionLabel(i)); expect(b != nullptr && b->isVisible()); if (b == nullptr) continue;
            b->onClick(); expectEquals((int) fx.getP(D::Division), i);
            for (int k = 0; k < D::numDivisions(); ++k) expect(o.button(D::divisionLabel(k))->getToggleState() == (k == i), "one is lit");
        }
        toggle(sync); expect(fx.getP(D::Sync) == 0.0f && o.knob(D::TimeMs)->isEnabled());
        for (int i = 0; i < D::numDivisions(); ++i) expect(! o.button(D::divisionLabel(i))->isVisible(), "no note lengths");
        toggle(sync); expect(fx.getP(D::Sync) == 1.0f && o.button(D::divisionLabel(0))->isVisible());
        const bool was = fx.getP(D::PingPong) > 0.5f; toggle(ping); expect((fx.getP(D::PingPong) > 0.5f) != was);
        for (int i = 0; i < (int) fx.getPresets().size(); ++i)
        {
            o.presets()->setSelectedItemIndex(i, juce::sendNotificationSync); tick(60);
            expect(sync->getToggleState() == (fx.getP(D::Sync) > 0.5f) && ping->getToggleState() == (fx.getP(D::PingPong) > 0.5f), "the buttons follow the preset");
        }
    }
};
static EffectEditorTests effectEditorTests;
