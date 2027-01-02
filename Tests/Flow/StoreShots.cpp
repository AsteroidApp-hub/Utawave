// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2027 Utawave

// Microsoft Store などの掲載に使う画面写真を撮る (普段のテストでは何もしない)。
//   UTAWAVE_STORE_IMAGE=フォルダ UTAWAVE_TEST_FILTER="store pictures" UtawaveFlowTests
//   UTAWAVE_STORE_LANGS=ja,en   言語を絞る (既定は 5 言語すべて)
//   UTAWAVE_STORE_ICON=PNG      Windows の窓の左上に出すアイコン (テストのプログラムには本体のアイコンが付かないため)
// 合成した曲を本物のメイン画面で開く。Windows では窓を実際に出して画面をそのまま撮り、
// Mac では窓を見せずに同じ部品を描いて重ねる (構図の確認用。掲載には Windows で撮ったものを使う)。
// GitHub で撮る手順は .github/workflows/store-pictures.yml

#include "FlowCommon.h"
#include "../../Source/Audio/builtin/BuiltInFactory.h"
#include "../../Source/Audio/builtin/BuiltInEffect.h"
#include "../../Source/Export/ExportDialog.h"
#include "../../Source/Tracks/MidiClip.h"

namespace peek
{
    FLOW_EXPOSE(music,            MusicEditor MainComponent::*)
    FLOW_EXPOSE(openPianoRollFor, void (MainComponent::*)(MidiClip*, Track*))
    FLOW_EXPOSE(openPluginEditor, void (MainComponent::*)(int, int))
}

#if JUCE_WINDOWS
bool captureWorkArea(std::vector<unsigned char>& bgra, int& width, int& height);   // TestWindows_win.cpp
#endif

namespace
{
constexpr double kBpm = 100.0, kBeat = 60.0 / kBpm, kBar = 4.0 * kBeat;
constexpr float  kZoom = 1.25f;                     // 1920 × 1080 の画面を、文字の読める大きさで使う
constexpr int    kWidth = 1536, kHeight = 864;      // kZoom を掛けて 1920 × 1080

// 曲の構成 (小節)
struct Part { int bar, bars; float level; };
const Part kParts[] { { 0, 4, 0.45f }, { 4, 8, 0.55f }, { 12, 4, 0.66f }, { 16, 8, 0.95f }, { 24, 4, 0.6f }, { 28, 8, 1.0f } };
constexpr int kBars = 36;

struct Sung { double start, length; int pitch; float level; };   // 秒

// 小節ごとの旋律 (拍・長さ・音の高さ)。歌とガイドの MIDI で同じものを使う
std::vector<Sung> melody(int firstBar, int bars, bool chorus)
{
    struct N { double at, len; int pitch; };
    using Bar = std::vector<N>;
    static const std::vector<Bar> verse {
        Bar { { 0, 0.5, 64 }, { 0.5, 0.5, 64 }, { 1, 1, 67 }, { 2, 0.5, 69 }, { 2.5, 1.4, 67 } },
        Bar { { 0, 0.5, 64 }, { 0.5, 0.5, 62 }, { 1, 1, 60 }, { 2, 1.3, 62 } },
        Bar { { 0, 0.5, 64 }, { 0.5, 0.5, 64 }, { 1, 1, 67 }, { 2, 0.5, 69 }, { 2.5, 0.5, 72 }, { 3, 0.9, 71 } },
        Bar { { 0, 1.5, 69 }, { 1.5, 1.6, 67 } } };
    static const std::vector<Bar> hook {
        Bar { { 0, 1, 72 }, { 1, 0.5, 71 }, { 1.5, 0.5, 72 }, { 2, 1, 76 }, { 3, 0.5, 74 }, { 3.5, 0.5, 72 } },
        Bar { { 0, 1.5, 74 }, { 1.5, 0.5, 72 }, { 2, 1.5, 71 } },
        Bar { { 0, 1, 72 }, { 1, 0.5, 71 }, { 1.5, 0.5, 69 }, { 2, 0.5, 67 }, { 2.5, 0.5, 69 }, { 3, 0.9, 72 } },
        Bar { { 0, 0.5, 71 }, { 0.5, 0.5, 72 }, { 1, 2.3, 74 } } };
    std::vector<Sung> v;
    for (int b = 0; b < bars; ++b)
        for (const auto& n : (chorus ? hook : verse)[(size_t) (b % 4)])
            v.push_back({ (firstBar + b) * kBar + n.at * kBeat, n.len * kBeat * 0.94, n.pitch, chorus ? 0.8f : 0.55f });
    return v;
}

void writeWav(const juce::File& f, const juce::AudioBuffer<float>& b)
{
    f.getParentDirectory().createDirectory();
    f.deleteFile();
    std::unique_ptr<juce::OutputStream> os = std::make_unique<juce::FileOutputStream>(f);
    auto w = juce::WavAudioFormat().createWriterFor(os, juce::AudioFormatWriterOptions{}.withSampleRate(kSr).withNumChannels(b.getNumChannels()).withBitsPerSample(24));
    w->writeFromAudioSampleBuffer(b, 0, b.getNumSamples());
}

// 歌に似た波形: 音節ごとに立ち上がって減り、強さが少しずつ違う。from 秒を頭にしたファイルを書く
void writeVoice(const juce::File& f, const std::vector<Sung>& notes, double from, double length, int shift, float gain, int seed)
{
    juce::Random r(seed);
    juce::AudioBuffer<float> b(1, (int) (length * kSr));
    b.clear();
    for (const auto& n : notes)
    {
        const double late = (r.nextDouble() - 0.3) * 0.03;
        const int first = (int) ((n.start + late - from) * kSr), num = (int) (n.length * kSr);
        const float level = gain * n.level * (0.6f + 0.55f * r.nextFloat());
        const double hz = 440.0 * std::pow(2.0, (n.pitch + shift - 69) / 12.0), fall = 0.35 + 0.5 * r.nextDouble();
        double phase = 0.0;
        for (int i = 0; i < num; ++i)
        {
            const double t = i / kSr, x = (double) i / num;
            phase += juce::MathConstants<double>::twoPi * hz * (1.0 + 0.006 * std::sin(36.0 * t) * juce::jmin(1.0, t * 3.0)) / kSr;
            double v = 0.0;
            for (int h = 1; h <= 7; ++h) v += std::sin(phase * h + h * 0.7) / (h * 1.15);
            const double breath = t < 0.045 ? (r.nextDouble() - 0.5) * 0.9 : 0.0;
            const double shape = juce::jmin(1.0, t / 0.035) * (1.0 - fall * x) * juce::jmin(1.0, (1.0 - x) * 9.0) * (0.9 + 0.1 * std::sin(21.0 * t));
            if (const int at = first + i; at >= 0 && at < b.getNumSamples())
                b.addSample(0, at, level * (float) ((0.42 * v + breath) * shape));
        }
    }
    writeWav(f, b);
}

// 伴奏 (ドラム・ベース・和音)
void writeBacking(const juce::File& f)
{
    juce::Random r(7);
    juce::AudioBuffer<float> b(2, (int) (kBars * kBar * kSr));
    b.clear();
    const int roots[] { 48, 43, 45, 41 };
    const auto add = [&](double at, double secs, float left, float right, auto wave)
    {
        const int first = (int) (at * kSr), num = (int) (secs * kSr);
        for (int i = 0; i < num && first + i < b.getNumSamples(); ++i)
        {
            const float v = (float) wave(i / kSr);
            b.addSample(0, first + i, v * left); b.addSample(1, first + i, v * right);
        }
    };
    const auto tone = [](double note) { return juce::MathConstants<double>::twoPi * 440.0 * std::pow(2.0, (note - 69.0) / 12.0); };
    for (const auto& part : kParts)
        for (int bar = part.bar; bar < part.bar + part.bars; ++bar)
        {
            const double at = bar * kBar;
            const int root = roots[bar % 4];
            const float g = part.level;
            const bool drums = part.bar > 0 || bar >= 2;
            for (const int step : { 0, 4, 7, 12 })
                add(at, kBar * 0.99, 0.05f * g * (step == 4 ? 1.3f : 1.0f), 0.05f * g * (step == 7 ? 1.3f : 1.0f), [&, w = tone(root + 12 + step)](double t)
                    { return (std::sin(w * t) + 0.5 * std::sin(2.003 * w * t) + 0.3 * std::sin(3.0 * w * t)) * juce::jmin(1.0, t * 9.0) * std::exp(-0.45 * t); });
            for (int i = 0; i < 8; ++i)
            {
                const double when = at + i * kBeat / 2;
                add(when, kBeat / 2 * 0.95, 0.17f * g, 0.17f * g, [&, w = tone(root - 12)](double t) { return (std::sin(w * t) + 0.4 * std::sin(2 * w * t)) * std::exp(-2.2 * t); });
                if (! drums) continue;
                add(when, 0.05, 0.05f * g, 0.07f * g, [&](double t) { return (r.nextDouble() * 2 - 1) * std::exp(-90.0 * t); });
                if (i % 4 == 0 || (i == 5 && bar % 2 == 1)) add(when, 0.25, 0.42f * g, 0.42f * g, [&](double t) { return std::sin(2 * 3.14159 * (48.0 * t + 4.5 * (1 - std::exp(-28.0 * t)))) * std::exp(-11.0 * t); });
                if (i % 4 == 2) add(when, 0.2, 0.28f * g, 0.28f * g, [&](double t) { return ((r.nextDouble() * 2 - 1) * 0.8 + std::sin(1160.0 * t)) * std::exp(-17.0 * t); });
            }
        }
    writeWav(f, b);
}

// 画面に出る名前
struct Words { const char *code, *backing, *vocal, *high, *low, *guide; const char* parts[6]; const char* song; };
const Words kWords[] {
    { "ja",      u8"オケ",     u8"メインボーカル", u8"ハモリ 上",  u8"ハモリ 下",  u8"ガイドメロ", { u8"イントロ", u8"Aメロ", u8"Bメロ", u8"サビ", u8"間奏", u8"ラスサビ" }, u8"歌ってみた" },
    { "en",      "Backing",    "Lead Vocal",       "Harmony High", "Harmony Low",  "Guide Melody", { "Intro", "Verse", "Pre-Chorus", "Chorus", "Interlude", "Last Chorus" }, "My Cover" },
    { "zh-Hans", u8"伴奏",     u8"主唱",           u8"和声 高",    u8"和声 低",    u8"引导旋律",   { u8"前奏", u8"主歌", u8"预副歌", u8"副歌", u8"间奏", u8"最后副歌" }, u8"翻唱" },
    { "zh-Hant", u8"伴奏",     u8"主唱",           u8"和聲 高",    u8"和聲 低",    u8"導唱旋律",   { u8"前奏", u8"主歌", u8"導歌", u8"副歌", u8"間奏", u8"最後副歌" }, u8"翻唱" },
    { "ko",      u8"반주",     u8"메인 보컬",      u8"화음 상",    u8"화음 하",    u8"가이드 멜로디", { u8"인트로", u8"벌스", u8"프리코러스", u8"후렴", u8"간주", u8"마지막 후렴" }, u8"커버곡" } };

struct StorePictures : FlowTest
{
    StorePictures() : FlowTest("store pictures") {}
    enum { Backing, Vocal, High, Low, Guide };

    juce::File folder, songFile;
    App* app { nullptr };
    std::unique_ptr<juce::DocumentWindow> window;   // Windows だけ

    void runTest() override
    {
        beginTest("pictures");
        const auto dir = juce::SystemStats::getEnvironmentVariable("UTAWAVE_STORE_IMAGE", {});
        if (dir.isEmpty()) { expect(true); return; }
        const auto langs = juce::StringArray::fromTokens(juce::SystemStats::getEnvironmentVariable("UTAWAVE_STORE_LANGS", "ja,en,zh-Hans,zh-Hant,ko"), ",", {});
        FlowDevice::get().silent = true;
        int nth = 0;
        for (const auto& w : kWords)
        {
            const auto language = (Localisation::Language) nth++;
            if (! langs.contains(w.code)) continue;
            Localisation::saveLanguage(language);
            Localisation::install(language);
            folder = juce::File(dir).getChildFile(w.code);
            folder.createDirectory();
            oneLanguage(w);
        }
        Localisation::saveLanguage(Localisation::Language::Japanese);
        Localisation::install(Localisation::Language::Japanese);
        juce::Desktop::getInstance().setGlobalScaleFactor(1.0f);
    }

    // ── 曲 ──
    Track* track(int i) { return app->tracks().getTrack(i); }
    juce::File audio(const juce::String& n) { return songFile.getParentDirectory().getChildFile("Audio").getChildFile(n); }

    void sing(Track* t, const juce::String& name, int bar, int bars, int shift, float gain, int seed, double lead = 0.5)
    {
        const double from = bar * kBar - lead * kBeat, length = bars * kBar + lead * kBeat;
        writeVoice(audio(name + ".wav"), melody(bar, bars, bar >= 16 && bar != 24), from, length, shift, gain, seed);
        auto* c = t->addClipToLane0(audio(name + ".wav"), from, length);
        c->setFadeInSecs(0.12); c->setFadeOutSecs(0.25);
    }
    // サビ: 3 回録り、2 → 3 → 1 回目の良い所をつないだ形
    void singTakes(Track* t)
    {
        const double from = 16 * kBar - 0.5 * kBeat, length = 8 * kBar + 0.5 * kBeat;
        const auto put = [&](Lane& lane, int take, double a, double b)
        {
            auto* c = lane.addClip(audio("Vocal_Chorus_Take" + juce::String(take) + ".wav"), from + a, b - a, t->getFormatManager(), t->getThumbnailCache());
            c->setFileOffset(a); c->setFadeInSecs(0.02); c->setFadeOutSecs(0.02);
        };
        for (int take = 1; take <= 3; ++take)
        {
            writeVoice(audio("Vocal_Chorus_Take" + juce::String(take) + ".wav"), melody(16, 8, true), from, length, 0, 0.75f + 0.07f * take, 40 + take);
            put(*t->ensureLane(take), take, 0.0, length);
        }
        const double cut1 = 2.85 * kBar, cut2 = 5.6 * kBar;
        put(*t->getLane(0), 2, 0.0, cut1); put(*t->getLane(0), 3, cut1, cut2); put(*t->getLane(0), 1, cut2, length);
    }
    void addGuide(Track* t, int bar, int bars)
    {
        auto* c = t->addMidiClip(bar * kBar, bars * kBar);
        const auto add = [&](int pitch, int velocity, double at, double length)
        {
            c->getSequence().addEvent(juce::MidiMessage::noteOn(1, pitch, (juce::uint8) velocity), at);
            c->getSequence().addEvent(juce::MidiMessage::noteOff(1, pitch), at + length);
        };
        static const int thirdBelow[] { -3, -3, -3, -3, -4, -3, -3, -3, -3, -4, -3, -4 };   // ハ長調の 3 度下
        for (const auto& n : melody(bar, bars, bar >= 16))
        {
            add(n.pitch, 70 + (n.pitch * 7) % 45, n.start - bar * kBar, n.length);
            if (bar >= 16) add(n.pitch + thirdBelow[n.pitch % 12], 58 + (n.pitch * 5) % 30, n.start - bar * kBar, n.length);
        }
        c->getSequence().updateMatchedPairs();
    }
    void effect(int slot, const char* id, std::vector<std::pair<int, float>> values)
    {
        auto p = BuiltInFactory::create(id);
        for (const auto& [i, v] : values) dynamic_cast<BuiltInEffect*>(p.get())->setP(i, v);
        track(Vocal)->getPluginChain().insertPluginAt(slot, std::move(p));
    }

    void build(const Words& w)
    {
        auto& a = *app;
        // 書き出しの画面に保存先が出るので、Windows (使い捨ての環境) では分かりやすい場所に作る
       #if JUCE_WINDOWS
        const juce::File songs("C:\\Utawave");
       #else
        const auto songs = root.getChildFile("Utawave");
       #endif
        songFile = songs.getChildFile(jp(w.song)).getChildFile(jp(w.song) + ".uta");
        songFile.getParentDirectory().deleteRecursively();
        create(a, songFile);
        FLOW_GET(a.mc, music).setBpm(kBpm);
        writeBacking(audio("Backing.wav"));
        a.addTrack(true); for (int i = 0; i < 3; ++i) a.addTrack();
        a.headers().onAddMidiTrack();
        const juce::uint32 colours[] { 0xff4a78a8, 0xffc9693c, 0xffa45d90, 0xff5f9a6a, 0xff7a5aa5 };
        const char* names[] { w.backing, w.vocal, w.high, w.low, w.guide };
        for (int i = 0; i < 5; ++i) { track(i)->setName(jp(names[i])); track(i)->setColour(juce::Colour(colours[i])); }

        track(Backing)->addClipToLane0(audio("Backing.wav"), 0.0, kBars * kBar);
        sing(track(Vocal), "Vocal_Verse", 4, 8, 0, 0.85f, 1);
        sing(track(Vocal), "Vocal_PreChorus", 12, 4, 0, 0.95f, 2, 0.0);
        singTakes(track(Vocal));
        sing(track(Vocal), "Vocal_LastChorus", 28, 8, 0, 0.95f, 5);
        sing(track(High), "HarmonyHigh_1", 16, 8, 4, 0.6f, 11); sing(track(High), "HarmonyHigh_2", 28, 8, 4, 0.62f, 12);
        sing(track(Low), "HarmonyLow_1", 20, 4, -5, 0.6f, 21);  sing(track(Low), "HarmonyLow_2", 28, 8, -5, 0.62f, 22);
        for (const int part : { 1, 2, 3, 5 }) addGuide(track(Guide), kParts[part].bar, kParts[part].bars);

        track(Backing)->setVolume(-6.0f); track(Vocal)->setVolume(-3.0f);
        track(High)->setVolume(-9.0f); track(High)->setPan(0.4f); track(Low)->setVolume(-10.0f); track(Low)->setPan(-0.4f);
        track(Guide)->setVolume(-20.0f); track(Guide)->setMuted(true);
        track(Vocal)->setReverbSend(0.35f); track(High)->setReverbSend(0.45f); track(Low)->setReverbSend(0.45f);
        effect(0, "utawave.eq",     { { 0, 95.0f }, { 1, 210.0f }, { 2, -3.0f }, { 4, 480.0f }, { 5, -2.5f }, { 10, 3600.0f }, { 11, 3.0f }, { 13, 11000.0f }, { 14, 4.0f } });
        effect(1, "utawave.comp",   { { 0, -24.0f }, { 1, 3.5f } });
        effect(2, "utawave.reverb", { { 0, 24.0f }, { 1, 0.7f } });

        static const juce::uint32 flags[] { 0xff44cccc, 0xff5599ff, 0xffaa66cc, 0xffff66aa, 0xff55cc55, 0xffff5555 };
        std::vector<Marker> markers;
        for (int i = 0; i < 6; ++i) markers.push_back({ kParts[i].bar * kBar, jp(w.parts[i]), juce::Colour(flags[i]) });
        a.timeline().setMarkers(markers);
        a.headers().refresh(); a.timeline().refresh(); a.headers().onTrackChanged();
        a.engine().invalidatePlayback();
        a.saveTo(songFile);
    }

    // ── 撮る ──
    juce::Component* main() { return window != nullptr ? window->getContentComponent() : &app->mc; }
    // 別の窓を、メイン画面の中の位置に置く
    static void place(App& a, juce::TopLevelWindow* w, int x, int y)
    {
        if (w != nullptr) w->setTopLeftPosition(a.mc.localPointToGlobal(juce::Point<int>(x, y)));
    }
    static void centre(App& a, juce::TopLevelWindow* w)
    {
        if (w != nullptr) place(a, w, (a.mc.getWidth() - w->getWidth()) / 2, (a.mc.getHeight() - w->getHeight()) / 2);
    }
    template <typename T> static juce::TopLevelWindow* windowOf()
    {
        auto* part = findInWindows<T>();
        return part != nullptr ? part->template findParentComponentOfClass<juce::TopLevelWindow>() : nullptr;
    }
    static std::vector<juce::TopLevelWindow*> editors()
    {
        std::vector<juce::TopLevelWindow*> v;
        for (int i = 0; i < juce::TopLevelWindow::getNumTopLevelWindows(); ++i)
            if (auto* w = dynamic_cast<PluginEditorWindow*>(juce::TopLevelWindow::getTopLevelWindow(i))) v.push_back(w);
        return v;
    }

    static void setWindowIcons()
    {
        const auto icon = juce::ImageFileFormat::loadFrom(juce::File(juce::SystemStats::getEnvironmentVariable("UTAWAVE_STORE_ICON", {})));
        if (icon.isValid())
            for (int i = 0; i < juce::TopLevelWindow::getNumTopLevelWindows(); ++i)
                if (auto* peer = juce::TopLevelWindow::getTopLevelWindow(i)->getPeer()) peer->setIcon(icon);
    }

    juce::Image picture(std::vector<juce::TopLevelWindow*> floating)
    {
       #if JUCE_WINDOWS
        juce::ignoreUnused(floating);
        std::vector<unsigned char> bgra; int w = 0, h = 0;
        if (! captureWorkArea(bgra, w, h)) return {};
        juce::Image img(juce::Image::RGB, w, h, false);
        juce::Image::BitmapData data(img, juce::Image::BitmapData::writeOnly);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
            {
                const auto* p = bgra.data() + ((size_t) y * (size_t) w + (size_t) x) * 4;
                data.setPixelColour(x, y, juce::Colour(p[2], p[1], p[0]));
            }
        return img;
       #else
        auto img = app->mc.createComponentSnapshot(app->mc.getLocalBounds(), true, kZoom);
        juce::Graphics g(img);
        for (auto* w : floating)
        {
            const auto top = app->mc.getLocalPoint(nullptr, w->getScreenPosition()).toFloat() * kZoom;
            g.drawImageAt(w->createComponentSnapshot(w->getLocalBounds(), true, kZoom), (int) top.x, (int) top.y);
        }
        return img;
       #endif
    }
    void save(const juce::String& name, std::vector<juce::TopLevelWindow*> floating = {})
    {
       #if JUCE_WINDOWS
        setWindowIcons();
       #endif
        pump(400);
        const auto img = picture(floating);
        expect(img.isValid() && img.getWidth() >= 1366 && img.getHeight() >= 768, name + ": " + juce::String(img.getWidth()) + " x " + juce::String(img.getHeight()));
        juce::FileOutputStream out(folder.getChildFile(name + ".png"));
        expect(out.openedOk() && out.setPosition(0) && out.truncate().wasOk() && juce::PNGImageFormat().writeImageToStream(img, out), name);
    }
    void waitForWaves()
    {
        expect(waitFor([&]
        {
            bool done = true;
            app->tracks().forEachAudioClip([&](AudioClip& c) { done = done && c.getThumbnail().isFullyLoaded(); return done; });
            return done;
        }, 60000), "waveforms are ready");
        pump(800);
    }
    void playFrom(double secs, double forSecs) { app->seek(secs); app->pressPlay(); app->waitForPosition(secs + forSecs); }

    void heights(std::initializer_list<int> h) { int i = 0; for (int v : h) track(i++)->setCustomHeight(v); app->headers().refresh(); app->timeline().refresh(); }

    void oneLanguage(const Words& w)
    {
        auto owned = std::make_unique<App>();
        app = owned.get();
        auto& a = *app;
        juce::Desktop::getInstance().setGlobalScaleFactor(1.0f);
       #if JUCE_WINDOWS
        juce::Desktop::getInstance().setGlobalScaleFactor(kZoom);
        window = std::make_unique<juce::DocumentWindow>("Utawave", juce::Colour(0xff1a1a1a), juce::DocumentWindow::allButtons);
        window->setUsingNativeTitleBar(true);
        window->setResizable(true, true);
        window->setContentNonOwned(&a.mc, true);
        window->centreWithSize(kWidth - 100, kHeight - 100);
        window->setVisible(true);
        window->setFullScreen(true);
        window->toFront(true);
       #else
        a.mc.setSize(kWidth, kHeight);
       #endif
        pump(200);
        build(w);
        auto& view = a.timeline();
        view.setHighlightUsedTakes(true);
        waitForWaves();

        // 1. 曲の全体 (サビを再生中)
        heights({ 110, 140, 110, 110, 90 });
        pump(100); view.zoomToFitAll();
        playFrom(18.2 * kBar, 1.6);
        save("1-main");
        a.pressStop(); pump(1500);   // メーターが下がりきるまで

        // 2. テイクを聴き比べて、良い所をつなぐ
        heights({ 60, 110, 100, 100, 60 });
        track(Vocal)->setLanesCollapsed(false); track(Vocal)->setCustomLaneHeight(92);
        a.headers().refresh(); view.refresh(); pump(100);
        view.setHorizontalZoom(view.getWidth() / (9.0 * 4.0));
        for (auto* bar : allParts<juce::ScrollBar>(view)) if (! bar->isVertical()) bar->setCurrentRangeStart(view.getScene().layout.widthOf(15.6 * kBar), juce::sendNotificationSync);
        a.seek(19.2 * kBar);
        view.setSelectionFocus(Vocal, 3); view.setSelectionRange(16 * kBar - 0.5 * kBeat + 2.85 * kBar, 16 * kBar - 0.5 * kBeat + 5.6 * kBar, true);
        save("2-takes");
        view.setSelectionRange(0.0, 0.0, false);
        track(Vocal)->setLanesCollapsed(true);

        // 3. 内蔵エフェクト (2 つとも隠れない置き方)
        heights({ 110, 140, 110, 110, 90 }); pump(100); view.zoomToFitAll();
        for (int slot = 0; slot < 2; ++slot) { (a.mc.*access(peek::openPluginEditorTag{}))(Vocal, slot); pump(120); }
        const auto fx = editors();
        expectEquals((int) fx.size(), 2);
        playFrom(28.5 * kBar, 1.5);
        arrange(fx);
        save("3-effects", fx);
        a.pressStop(); pump(1500);   // メーターが下がりきるまで
        while (! editors().empty()) { dynamic_cast<juce::DocumentWindow*>(editors().front())->closeButtonPressed(); pump(80); }

        // 4. ピアノロール
        auto* guide = track(Guide)->getMidiClip(2);
        a.seek(16.5 * kBar);
        (a.mc.*access(peek::openPianoRollForTag{}))(guide, track(Guide)); pump(200);
        if (auto* roll = windowOf<PianoRollEditor>()) { roll->setSize(1240, 620); centre(a, roll); pump(100); frameNotes(*findInWindows<PianoRollEditor>()); save("4-pianoroll", { roll }); dynamic_cast<juce::DocumentWindow*>(roll)->closeButtonPressed(); pump(80); }
        else expect(false, "piano roll");

        // 5. 書き出し
        a.press('e', juce::ModifierKeys::commandModifier);
        waitFor([] { return findInWindows<ExportDialog>() != nullptr; }, 3000);
        if (auto* d = windowOf<ExportDialog>()) { centre(a, d); save("5-export", { d }); dynamic_cast<juce::DocumentWindow*>(d)->closeButtonPressed(); pump(80); }
        else expect(false, "export window");

        a.saveTo(songFile);
        if (window != nullptr) { window->clearContentComponent(); window.reset(); }
        app = nullptr;
        owned.reset();
    }
    // 音符が画面いっぱいに見える大きさと位置にする (ホイールで動かす)
    static void frameNotes(PianoRollEditor& roll)
    {
        const auto wheel = [&](float amount, int mods)
        {
            juce::MouseWheelDetails w {}; w.deltaY = amount;
            const juce::Point<int> at(PianoRollLayout::kKeyboardW, 200);
            roll.mouseWheelMove(mouseAt(roll, at, mods, at), w);
        };
        for (int i = 0; i < 8; ++i) wheel(0.0001f, juce::ModifierKeys::altModifier);   // 半音 1 つを 14 → 22 px
        wheel(-1.5f, juce::ModifierKeys::commandModifier);                             // 4 小節半が入る幅
        wheel(1000.0f, 0);
        wheel(-((127 - 68) * 22 - (roll.getHeight() - PianoRollLayout::kTopH - 80) / 2) / 60.0f, 0);   // 68 番の音を真ん中に
    }
    void arrange(const std::vector<juce::TopLevelWindow*>& fx)
    {
        for (auto* w : fx)
            if (auto* p = dynamic_cast<PluginEditorWindow*>(w)->getPlugin(); p == track(Vocal)->getPluginChain().getPlugin(0)) place(*app, w, 212, 112);
            else                                                                                                              place(*app, w, 868, 372);
    }
};
StorePictures storePictures;

} // namespace
