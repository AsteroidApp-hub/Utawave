// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — 処理時間の計測ツール (開発用・オーディオ機器なしで動く)
//
// 重いプロジェクトで「どこに時間がかかっているか」を測る。Release ビルドで使うこと
// (Debug は最適化が無く、数字が実際のアプリとかけ離れる)。
//
//   UtawaveBench                       合成した重いプロジェクトで計測 (一時フォルダに作って最後に消す)
//   UtawaveBench --project <file.uta>  既存のプロジェクトで計測 (プロジェクトには書き込まない。
//                                      VST3 は復元しない = 内蔵エフェクトのみ)
// 主なオプション:
//   --tracks N        合成プロジェクトのトラック数 (既定 24)
//   --seconds S       合成プロジェクトの曲の長さ (秒・既定 180)
//   --no-plugins      合成プロジェクトに内蔵エフェクトを挿さない
//   --block N         再生のブロックサイズ (既定 512)
//   --play S          再生の計測時間 (秒・既定 10)
//   --fast            再生を実時間に合わせず全速で回す (先読みが追いつかない分だけ遅く出る)
//   --json <file>     結果を JSON で書き出す (変更前後の比較用)
//   --keep            合成プロジェクトを消さずに残す
//   --no-draw         タイムラインの描画の計測を省く
//   --vst             プロジェクトの VST3 も読み込む (アプリのプラグイン一覧を読み取り専用で使う)
//   --vst-insert <名前> 合成プロジェクトの全トラックに、その名前の VST3 を挿して測る (--vst も有効になる)
// コンソール出力は ASCII のみ。

#include <JuceHeader.h>
#include "../Source/Audio/AudioEngine.h"
#include "../Source/Audio/AudioFileImporter.h"
#include "../Source/Audio/LufsMeter.h"
#include "../Source/Audio/builtin/BuiltInFactory.h"
#include "../Source/Export/ExportEngine.h"
#include "../Source/Project/ProjectManager.h"
#include "../Source/Tracks/TrackManager.h"
#include "../Source/Tracks/Track.h"
#include "../Source/Tracks/AudioClip.h"
#include "../Source/VST/PluginChain.h"
#include "../Source/VST/PluginManager.h"
#include "../Source/UI/TimelineView.h"
#include <cstdio>
#include <algorithm>
#include <vector>

namespace
{
constexpr double kSr = 48000.0;

struct Options
{
    juce::File project;
    int    tracks = 24;
    double seconds = 180.0;
    bool   plugins = true;
    int    block = 512;
    double playSecs = 10.0;
    bool   fast = false;
    juce::File json;
    bool   keep = false;
    bool   draw = true;
    bool   vst = false;
    juce::String vstInsert;
};

struct FakeDevice : juce::AudioIODevice
{
    int block;
    explicit FakeDevice(int b) : juce::AudioIODevice("BenchDevice", "Bench"), block(b) {}
    juce::StringArray getOutputChannelNames() override        { return { "L", "R" }; }
    juce::StringArray getInputChannelNames() override         { return { "In 1", "In 2" }; }
    juce::Array<double> getAvailableSampleRates() override    { return { kSr }; }
    juce::Array<int> getAvailableBufferSizes() override       { return { block }; }
    int getDefaultBufferSize() override                       { return block; }
    juce::String open(const juce::BigInteger&, const juce::BigInteger&, double, int) override { return {}; }
    void close() override {}
    bool isOpen() override { return true; }
    void start(juce::AudioIODeviceCallback*) override {}
    void stop() override {}
    bool isPlaying() override { return false; }
    juce::String getLastError() override { return {}; }
    int getCurrentBufferSizeSamples() override { return block; }
    double getCurrentSampleRate() override { return kSr; }
    int getCurrentBitDepth() override { return 32; }
    juce::BigInteger getActiveOutputChannels() const override { juce::BigInteger b; b.setRange(0, 2, true); return b; }
    juce::BigInteger getActiveInputChannels() const override  { juce::BigInteger b; b.setRange(0, 2, true); return b; }
    int getOutputLatencyInSamples() override { return 0; }
    int getInputLatencyInSamples() override  { return 0; }
};

double nowMs() { return juce::Time::getMillisecondCounterHiRes(); }

// 結果の 1 行 (表示と JSON の両方に使う)
struct Result { juce::String key, label, value; double number; };
std::vector<Result> results;

void report(const juce::String& key, const juce::String& label, double number, const juce::String& unit)
{
    const auto value = juce::String(number, number < 10.0 ? 2 : 1) + " " + unit;
    results.push_back({ key, label, value, number });
    std::printf("  %-44s %s\n", label.toRawUTF8(), value.toRawUTF8());
    std::fflush(stdout);
}

// 歌のオケらしい負荷にするため、倍音 + 揺らぎ + ノイズの 24bit WAV を作る
bool writeSourceWav(const juce::File& f, double seconds, double sr, int channels, double baseHz, juce::Random& rng)
{
    f.deleteFile();
    std::unique_ptr<juce::OutputStream> os(f.createOutputStream());
    if (os == nullptr) return false;
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor(os, juce::AudioFormatWriterOptions{}
                                              .withSampleRate(sr).withNumChannels(channels).withBitsPerSample(24));
    if (writer == nullptr) return false;
    const int total = (int) (seconds * sr);
    const int block = 32768;
    juce::AudioBuffer<float> buf(channels, block);
    double phase = 0.0;
    for (int pos = 0; pos < total; pos += block)
    {
        const int n = std::min(block, total - pos);
        for (int i = 0; i < n; ++i)
        {
            const double t = (pos + i) / sr;
            phase += baseHz * (1.0 + 0.01 * std::sin(6.28318 * 0.3 * t)) / sr;
            double s = 0.0;
            for (int k = 1; k <= 8; ++k) s += std::sin(6.28318 * k * phase) / k;
            const float v = (float) (0.15 * s + 0.02 * (rng.nextFloat() * 2.0f - 1.0f));
            for (int c = 0; c < channels; ++c) buf.setSample(c, i, c == 0 ? v : v * 0.9f);
        }
        writer->writeFromAudioSampleBuffer(buf, 0, n);
    }
    return true;
}

void addBuiltIn(PluginChain& chain, const char* id)
{
    if (auto p = BuiltInFactory::create(id)) chain.addPlugin(std::move(p));
}

// 合成プロジェクト: トラックごとに長い音声を複数クリップに分けて置き、一部はテイクも持つ。
// 内蔵エフェクトは各トラックに EQ + コンプ、4 本に 1 本はディエッサー + リバーブ、マスターに EQ + マキシマイザー
bool buildSyntheticProject(const juce::File& projFile, const Options& o, PluginManager* pm)
{
    // --vst-insert: 一覧から名前で探す (完全一致優先・無ければ部分一致)
    juce::PluginDescription insertDesc;
    bool haveInsert = false;
    if (pm != nullptr && o.vstInsert.isNotEmpty())
    {
        for (const auto& d : pm->getKnownPluginList().getTypes())
            if (d.name.equalsIgnoreCase(o.vstInsert)) { insertDesc = d; haveInsert = true; break; }
        if (!haveInsert)
            for (const auto& d : pm->getKnownPluginList().getTypes())
                if (d.name.containsIgnoreCase(o.vstInsert)) { insertDesc = d; haveInsert = true; break; }
        if (haveInsert) std::printf("Inserting VST3 \"%s\" on every track\n", insertDesc.name.toRawUTF8());
        else { std::printf("VST3 \"%s\" is not in the plugin list\n", o.vstInsert.toRawUTF8()); return false; }
    }
    auto folder = projFile.getParentDirectory();
    auto audio  = folder.getChildFile("Audio");
    audio.createDirectory();

    juce::Random rng(1234);
    const int numFiles = std::min(o.tracks, 8);
    std::vector<juce::File> files;
    std::printf("Generating %d source files (%.0f s each)...\n", numFiles, o.seconds);
    std::fflush(stdout);
    for (int k = 0; k < numFiles; ++k)
    {
        auto f = audio.getChildFile("Source_" + juce::String(k + 1) + ".wav");
        if (!writeSourceWav(f, o.seconds, kSr, k % 2 == 0 ? 2 : 1, 110.0 * (1 + k % 4), rng)) return false;
        files.push_back(f);
    }

    juce::AudioFormatManager fmt; fmt.registerBasicFormats();
    TrackManager tm(fmt);
    PluginChain master;
    for (int t = 0; t < o.tracks; ++t)
    {
        const auto& f = files[(size_t) (t % numFiles)];
        auto* track = tm.addTrack("Track " + juce::String(t + 1), t % numFiles % 2 == 0);
        track->setVolume(-6.0f + (float) (t % 5));
        track->setPan(((t % 7) - 3) / 3.0f);
        if (t % 2 == 0) track->setReverbSend(0.2f);

        const int pieces = 4;
        const double len = o.seconds / pieces;
        for (int p = 0; p < pieces; ++p)
            if (auto* c = track->addClip(f, p * len, len - 0.05))
                c->setFileOffset(p * len);
        if (t % 3 == 0)
            if (auto* lane = track->ensureLane(1))
                lane->addClip(f, 0.0, o.seconds * 0.5, track->getFormatManager(), track->getThumbnailCache());

        if (haveInsert)
        {
            juce::String err;
            if (auto inst = pm->getFormatManager().createPluginInstance(insertDesc, kSr, o.block, err))
                track->getPluginChain().addPlugin(std::move(inst));
            else
                std::printf("  could not create the VST3: %s\n", err.toRawUTF8());
        }
        if (o.plugins)
        {
            addBuiltIn(track->getPluginChain(), "utawave.eq");
            addBuiltIn(track->getPluginChain(), "utawave.comp");
            if (t % 4 == 0)
            {
                addBuiltIn(track->getPluginChain(), "utawave.deesser");
                addBuiltIn(track->getPluginChain(), "utawave.reverb");
            }
        }
    }
    if (o.plugins)
    {
        addBuiltIn(master, "utawave.eq");
        addBuiltIn(master, "utawave.maximizer");
    }

    AppSettings settings;
    std::vector<Marker> markers;
    double bpm = 120.0, ls = 0, le = 0, head = 0, ppb = 60.0;
    bool la = false;
    ProjectManager::State s;
    s.trackManager = &tm; s.appSettings = &settings; s.markers = &markers;
    s.bpm = &bpm; s.loopStartSecs = &ls; s.loopEndSecs = &le; s.loopActive = &la;
    s.playheadSecs = &head; s.pixelsPerBeat = &ppb; s.masterChain = &master;
    return ProjectManager::save(projFile, s);
}

struct Loaded
{
    juce::AudioFormatManager fmt;
    std::unique_ptr<TrackManager> tm;
    AppSettings settings;
    std::vector<Marker> markers;
    std::vector<juce::String> missing;
    double bpm = 120, ls = 0, le = 0, head = 0, ppb = 60;
    bool la = false;

    Loaded() { fmt.registerBasicFormats(); tm = std::make_unique<TrackManager>(fmt); }

    bool load(const juce::File& projFile, PluginChain* master, PluginManager* pm = nullptr, int block = 512)
    {
        ProjectManager::State s;
        s.pluginManager = pm; s.pluginSampleRate = kSr; s.pluginBlockSize = block;
        s.trackManager = tm.get(); s.appSettings = &settings; s.markers = &markers;
        s.bpm = &bpm; s.loopStartSecs = &ls; s.loopEndSecs = &le; s.loopActive = &la;
        s.playheadSecs = &head; s.pixelsPerBeat = &ppb; s.masterChain = master; s.missingFiles = &missing;
        return ProjectManager::load(projFile, s);
    }

    void stateForSave(ProjectManager::State& s, PluginChain* master)
    {
        s.trackManager = tm.get(); s.appSettings = &settings; s.markers = &markers;
        s.bpm = &bpm; s.loopStartSecs = &ls; s.loopEndSecs = &le; s.loopActive = &la;
        s.playheadSecs = &head; s.pixelsPerBeat = &ppb; s.masterChain = master;
    }
};

int countClips(TrackManager& tm)
{
    int n = 0;
    tm.forEachAudioClip([&](AudioClip&) { ++n; return true; });
    return n;
}

double projectEnd(TrackManager& tm)
{
    double end = 0.0;
    tm.forEachAudioClip([&](AudioClip& c) { end = std::max(end, c.getStartPosition() + c.getDuration()); return true; });
    return end;
}

// 全クリップの波形が読み終わるまで待つ (上限 timeoutSec)。かかった時間 (ms) を返す。時間切れは負
double waitThumbnails(TrackManager& tm, double timeoutSec)
{
    const double t0 = nowMs();
    for (;;)
    {
        int pending = 0;
        tm.forEachAudioClip([&](AudioClip& c) { if (!c.getThumbnail().isFullyLoaded()) ++pending; return true; });
        if (pending == 0) return nowMs() - t0;
        if (nowMs() - t0 > timeoutSec * 1000.0) return -1.0;
        juce::Thread::sleep(5);
    }
}

struct PlayStats { double avgMs = 0, p99Ms = 0, maxMs = 0, budgetMs = 0; int overruns = 0; int blocks = 0;
                   juce::String overrunAt; };

PlayStats measurePlayback(AudioEngine& engine, int block, double seconds, bool fast, double startSec)
{
    PlayStats st;
    st.budgetMs = 1000.0 * block / kSr;
    const int numBlocks = std::max(1, (int) (seconds * kSr / block));
    std::vector<double> times;
    times.reserve((size_t) numBlocks);
    juce::AudioBuffer<float> out(2, block), in(2, block);
    in.clear();
    const float* ins[2] = { in.getReadPointer(0), in.getReadPointer(1) };

    engine.setPosition(startSec);
    engine.play();
    const double start = nowMs();
    for (int b = 0; b < numBlocks; ++b)
    {
        if (!fast)
        {
            // 実時間に合わせる (ディスクの先読みスレッドが実際と同じ条件で追いつけるように)
            const double due = start + b * st.budgetMs;
            while (nowMs() < due) juce::Thread::sleep(std::max(0, (int) (due - nowMs()) - 1));
        }
        out.clear();
        float* chans[2] = { out.getWritePointer(0), out.getWritePointer(1) };
        const double t0 = nowMs();
        engine.audioDeviceIOCallbackWithContext(ins, 2, chans, 2, block, {});
        times.push_back(nowMs() - t0);
    }
    engine.stop();

    st.blocks = (int) times.size();
    double sum = 0.0;
    for (size_t i = 0; i < times.size(); ++i)
    {
        const double t = times[i];
        sum += t; st.maxMs = std::max(st.maxMs, t);
        if (t > st.budgetMs)
        {
            ++st.overruns;
            if (st.overruns <= 8) st.overrunAt << (st.overrunAt.isEmpty() ? "" : ", ") << (int) i;
        }
    }
    st.avgMs = sum / (double) times.size();
    std::sort(times.begin(), times.end());
    st.p99Ms = times[(size_t) std::min<double>((double) times.size() - 1, 0.99 * (double) times.size())];
    return st;
}

void reportPlay(const juce::String& key, const juce::String& name, const PlayStats& s)
{
    report(key + ".avg_load", name + ": average load", 100.0 * s.avgMs / s.budgetMs, "%");
    report(key + ".p99_ms",   name + ": slowest 1% of blocks", s.p99Ms, "ms");
    report(key + ".max_ms",   name + ": slowest block", s.maxMs, "ms");
    report(key + ".overruns", name + ": blocks over the deadline", s.overruns, "of " + juce::String(s.blocks));
    if (s.overrunAt.isNotEmpty()) std::printf("    (late blocks: #%s)\n", s.overrunAt.toRawUTF8());
}

// ── タイムラインの描画 (画面の重さ) ──
// 実アプリと同じ TimelineView を画像へ描かせて 1 回の描画時間を測る (Mac は CoreGraphics の画像)。
struct DrawStats { double avg = 0, max = 0; int n = 0; };

DrawStats timePaints(TimelineView& tv, juce::Image& img, int count, const std::function<void(int)>& before = {},
                     juce::Rectangle<int> clip = {})
{
    DrawStats st;
    double sum = 0.0;
    for (int i = 0; i < count; ++i)
    {
        if (before) before(i);
        juce::Graphics g(img);
        if (! clip.isEmpty()) g.reduceClipRegion(clip);
        const double t0 = nowMs();
        tv.paintEntireComponent(g, false);
        const double t = nowMs() - t0;
        sum += t; st.max = std::max(st.max, t); ++st.n;
        if (juce::SystemStats::getEnvironmentVariable("UTAWAVE_BENCH_VERBOSE", {}).isNotEmpty())
            std::printf("      paint %d: %.2f ms (zoom %.2f px/beat)\n", i, t, tv.getHorizontalZoom());
    }
    st.avg = sum / std::max(1, st.n);
    return st;
}

void reportDraw(const juce::String& key, const juce::String& name, const DrawStats& s)
{
    report(key + ".avg_ms", name + " (average)", s.avg, "ms");
    if (s.n > 1) report(key + ".max_ms", name + " (slowest)", s.max, "ms");
}

void benchTimeline(TrackManager& tm, const AppSettings& settings, double songEnd)
{
    constexpr int W = 1600, H = 1000;
    TimelineView tv(tm);
    tv.setAppSettings(settings);
    tv.setBpm(settings.initialBpm > 0 ? settings.initialBpm : 120.0);
    tv.setSampleRate(kSr);
    tv.setSize(W, H);
    tv.refresh();
    // 解析用: UTAWAVE_BENCH_IMAGE_BUDGET_MB=上限 (MB) で波形画像のメモリ上限を変える
    if (const auto mb = juce::SystemStats::getEnvironmentVariable("UTAWAVE_BENCH_IMAGE_BUDGET_MB", {}).getIntValue(); mb > 0)
        tv.setWaveformImageBudgetBytes((size_t) mb * 1024 * 1024);
    juce::Image img(juce::Image::ARGB, W, H, true);

    auto wheel = [&tv](float dx, float dy, juce::ModifierKeys mods)
    {
        juce::MouseEvent e(juce::Desktop::getInstance().getMainMouseSource(), { 800.0f, 500.0f }, mods,
                           0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &tv, &tv, juce::Time::getCurrentTime(),
                           { 800.0f, 500.0f }, juce::Time::getCurrentTime(), 0, false);
        juce::MouseWheelDetails w { dx, dy, false, false, false };
        tv.mouseWheelMove(e, w);
    };

    // 解析用: UTAWAVE_BENCH_SNAPSHOT=フォルダ で代表的な拡大率の描画を PNG に保存する (描画変更の前後比較用)
    if (const auto snapDir = juce::SystemStats::getEnvironmentVariable("UTAWAVE_BENCH_SNAPSHOT", {}); snapDir.isNotEmpty())
    {
        juce::File dir(snapDir);
        dir.createDirectory();
        tv.zoomToFitAll();
        const double fit = tv.getHorizontalZoom();
        int idx = 0;
        for (double ppb : { fit, fit * 2.0, fit * 3.3, (W - 200) / 32.0 })
        {
            tv.setHorizontalZoom(ppb);
            tv.setPlayheadPosition(songEnd * 0.3);
            juce::Image snap(juce::Image::ARGB, W, H, true);
            { juce::Graphics g(snap); tv.paintEntireComponent(g, false); }
            juce::PNGImageFormat png;
            juce::FileOutputStream os(dir.getChildFile("snap" + juce::String(idx++) + ".png"));
            if (os.openedOk()) { os.setPosition(0); os.truncate(); png.writeImageToStream(snap, os); }
        }
    }

    tv.zoomToFitAll();
    reportDraw("draw.whole_first", "whole song, first paint (no waveform images)", timePaints(tv, img, 1));
    reportDraw("draw.whole", "whole song", timePaints(tv, img, 20));

    // 普通の拡大: 8 小節 (4/4・32 拍) が画面に入る程度
    const double normalPpb = (W - 200) / 32.0;
    tv.setHorizontalZoom(normalPpb);
    tv.setPlayheadPosition(songEnd * 0.3);
    timePaints(tv, img, 1);   // 波形画像を作らせる
    reportDraw("draw.normal", "8 bars on screen", timePaints(tv, img, 20));
    // 解析用: UTAWAVE_BENCH_FULL_LOOP=秒 で 8 小節表示の全体描き直しを回し続ける (ドラッグ中と同じ描き直し)
    if (const auto fl = juce::SystemStats::getEnvironmentVariable("UTAWAVE_BENCH_FULL_LOOP", {}).getDoubleValue(); fl > 0)
    {
        const double until = nowMs() + fl * 1000.0;
        while (nowMs() < until) timePaints(tv, img, 10);
    }

    // 横スクロール (Shift+ホイール 1 回 = 100px)
    reportDraw("draw.scroll", "horizontal scrolling (60 steps)",
               timePaints(tv, img, 60, [&](int) { wheel(-0.5f, 0.0f, juce::ModifierKeys::shiftModifier); }));

    // 拡大率を 10 段階で変える (止まった後の描き直し = 波形画像の作り直しを含む)
    {
        tv.zoomToFitAll();
        const double from = tv.getHorizontalZoom(), to = normalPpb * 4.0;
        reportDraw("draw.zoom", "zoom level change (10 steps)",
                   timePaints(tv, img, 10, [&](int i) { tv.setHorizontalZoom(from * std::pow(to / from, (i + 1) / 10.0)); }));
    }

    // 解析用: UTAWAVE_BENCH_ZOOM_LOOP=倍率(px/beat) で、その倍率付近の描き直し (波形画像の作り直し) を 10 秒回す
    if (const auto zl = juce::SystemStats::getEnvironmentVariable("UTAWAVE_BENCH_ZOOM_LOOP", {}).getDoubleValue(); zl > 0)
    {
        const double until = nowMs() + 10000.0;
        int k = 0;
        while (nowMs() < until) timePaints(tv, img, 1, [&](int) { tv.setHorizontalZoom(zl * (1.0 + 0.001 * (++k % 2))); });
    }

    // サンプル単位まで拡大
    tv.setHorizontalZoom(tv.maxPixelsPerBeat());
    tv.setPlayheadPosition(songEnd * 0.3);
    timePaints(tv, img, 1);
    reportDraw("draw.sample_level", "sample-level zoom", timePaints(tv, img, 10));

    // 再生中: 再生バー周辺の細い帯だけの描き直し (毎フレーム起きる)
    tv.setHorizontalZoom(normalPpb);
    timePaints(tv, img, 1);
    reportDraw("draw.playhead_strip", "playback: redraw a strip at the play bar",
               timePaints(tv, img, 120, {}, { 700, 0, 12, H }));
    // 解析用: 環境変数 UTAWAVE_BENCH_STRIP_LOOP=秒 で再生中の描き直しを回し続ける (sample 等で内訳を見る)
    if (const auto loopSecs = juce::SystemStats::getEnvironmentVariable("UTAWAVE_BENCH_STRIP_LOOP", {}).getDoubleValue(); loopSecs > 0)
    {
        const double until = nowMs() + loopSecs * 1000.0;
        while (nowMs() < until) timePaints(tv, img, 10, {}, { 700, 0, 12, H });
    }

    // 描画用の波形画像のメモリ: 普通の拡大で曲の頭から終わりまでスクロールした後の合計
    {
        auto imageMB = [&tm]()
        {
            double bytes = 0.0;
            tm.forEachAudioClip([&](AudioClip& c)
            {
                auto& wc = c.getWaveformCache();
                if (wc.image.isValid())    bytes += (double) wc.image.getWidth() * wc.image.getHeight() * 4.0;
                if (wc.bigImage.isValid()) bytes += (double) wc.bigImage.getWidth() * wc.bigImage.getHeight() * 4.0;
                return true;
            });
            return bytes / (1024.0 * 1024.0);
        };
        tv.setHorizontalZoom(normalPpb);
        // (画像は等倍で描くので、Retina 画面ではこの約 4 倍になる)
        const double pxPerSec = normalPpb * (settings.initialBpm > 0 ? settings.initialBpm : 120.0) / 60.0;
        const int steps = std::max(1, (int) (songEnd * pxPerSec / 100.0));
        tv.zoomToFitAll(); tv.setHorizontalZoom(normalPpb);
        for (int i = 0; i < steps; ++i) { wheel(-0.5f, 0.0f, juce::ModifierKeys::shiftModifier); timePaints(tv, img, 1); }
        // 人の操作の間合い (1 秒以上) を置いてから別の拡大率で描く = 新しい画像を作った描画で上限を確かめる
        juce::Thread::sleep(1200);
        tv.setHorizontalZoom(normalPpb * 1.5);
        timePaints(tv, img, 1);
        report("draw.waveform_images_mb", "waveform images in memory after scrolling the song", imageMB(), "MB");
    }

    // テイクを全部展開して全体表示
    int expanded = 0;
    for (int i = 0; i < tm.getTrackCount(); ++i)
        if (auto* t = tm.getTrack(i); t != nullptr && t->getLaneCount() > 1) { t->setLanesCollapsed(false); ++expanded; }
    tv.refresh();
    tv.zoomToFitAll();
    timePaints(tv, img, 1);
    reportDraw("draw.takes_expanded", "whole song, " + juce::String(expanded) + " tracks with takes open", timePaints(tv, img, 10));
}

bool parseArgs(int argc, char* argv[], Options& o)
{
    const auto cwd = juce::File::getCurrentWorkingDirectory();
    for (int i = 1; i < argc; ++i)
    {
        const auto a = juce::String::fromUTF8(argv[i]);   // 日本語のパスも通るように UTF-8 として読む
        auto next = [&]() { return (i + 1 < argc) ? juce::String::fromUTF8(argv[++i]) : juce::String(); };
        if      (a == "--project")    o.project = cwd.getChildFile(next());
        else if (a == "--tracks")     o.tracks = std::max(1, next().getIntValue());
        else if (a == "--seconds")    o.seconds = std::max(5.0, next().getDoubleValue());
        else if (a == "--no-plugins") o.plugins = false;
        else if (a == "--block")      o.block = juce::jlimit(32, 8192, next().getIntValue());
        else if (a == "--play")       o.playSecs = std::max(1.0, next().getDoubleValue());
        else if (a == "--fast")       o.fast = true;
        else if (a == "--json")       o.json = cwd.getChildFile(next());
        else if (a == "--keep")       o.keep = true;
        else if (a == "--no-draw")    o.draw = false;
        else if (a == "--vst")        o.vst = true;
        else if (a == "--vst-insert") { o.vstInsert = next(); o.vst = true; }
        else
        {
            std::printf("Usage: UtawaveBench [--project file.uta] [--tracks N] [--seconds S] [--no-plugins]\n"
                        "                    [--block N] [--play S] [--fast] [--json out.json] [--keep]\n");
            return false;
        }
    }
    return true;
}
}

int main(int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI gui;
    Options o;
    if (!parseArgs(argc, argv, o)) return 2;

   #if JUCE_DEBUG
    std::printf("NOTE: this is a Debug build. Numbers are much slower than the real app; use Release.\n");
   #endif

    const bool synthetic = (o.project == juce::File());

    // --vst: アプリのプラグイン一覧を読み取り専用で使う (initialise は呼ばない = スキャナを起動しない・
    // 一覧へ書き込まない)
    std::unique_ptr<PluginManager> pm;
    if (o.vst)
    {
        pm = std::make_unique<PluginManager>();
        juce::addDefaultFormatsToManager(pm->getFormatManager());
        pm->load();
        std::printf("Plugin list: %d plugins known\n", pm->getKnownPluginList().getNumTypes());
    }
    juce::File workDir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("UtawaveBench");
    juce::File projFile;
    if (synthetic)
    {
        workDir.deleteRecursively();
        projFile = workDir.getChildFile("BenchProject").getChildFile("BenchProject.uta");
        projFile.getParentDirectory().createDirectory();
        if (!buildSyntheticProject(projFile, o, pm.get())) { std::printf("Failed to build the test project\n"); return 1; }
    }
    else
    {
        if (!o.project.existsAsFile()) { std::printf("Project not found\n"); return 2; }
        projFile = o.project;
        workDir.deleteRecursively();
        workDir.createDirectory();
    }

    std::printf("\nProject: %s\n", projFile.getFullPathName().toRawUTF8());
    std::printf("CPU cores: %d, block %d samples (%.1f ms), %s playback\n\n",
                juce::SystemStats::getNumCpus(), o.block, 1000.0 * o.block / kSr,
                o.fast ? "full-speed" : "real-time paced");

    AudioEngine engine;
    FakeDevice device(o.block);

    // ── プロジェクトを開く ──
    std::printf("[Open project]\n");
    Loaded proj;
    double t0 = nowMs();
    if (!proj.load(projFile, &engine.getMasterChain(), pm.get(), o.block)) { std::printf("Failed to load the project\n"); return 1; }
    report("open.load_ms", pm ? "load .uta (tracks, clips, all plugins)" : "load .uta (tracks, clips, built-in effects)",
           nowMs() - t0, "ms");
    {
        int builtIn = 0, vst = 0;
        auto countChain = [&](PluginChain& ch)
        {
            for (int i = 0; i < ch.getNumPlugins(); ++i)
                if (auto* p = ch.getPlugin(i))
                    (p->getPluginDescription().pluginFormatName == "Utawave" ? builtIn : vst)++;
        };
        for (int i = 0; i < proj.tm->getTrackCount(); ++i) countChain(proj.tm->getTrack(i)->getPluginChain());
        countChain(engine.getMasterChain());
        std::printf("  (plugins: %d built-in, %d VST3%s)\n", builtIn, vst, pm ? "" : " - run with --vst to load VST3");
    }
    const int numTracks = proj.tm->getTrackCount();
    const int numClips  = countClips(*proj.tm);
    const double songEnd = projectEnd(*proj.tm);
    std::printf("  (%d tracks, %d audio clips, %.1f s long, %d missing files)\n",
                numTracks, numClips, songEnd, (int) proj.missing.size());

    const double thumbCold = waitThumbnails(*proj.tm, 600.0);
    if (thumbCold >= 0) report("open.waveforms_cold_ms", "waveforms (no cache)", thumbCold, "ms");
    else std::printf("  waveforms (no cache): did not finish within 600 s\n");

    if (synthetic)
    {
        auto folder = projFile.getParentDirectory();
        auto cacheFile = folder.getChildFile("Cache").getChildFile("thumbnails.bin");
        t0 = nowMs();
        proj.tm->saveThumbnailCache(cacheFile, folder.getChildFile("Audio"), true);
        report("open.waveform_cache_save_ms", "save waveform cache", nowMs() - t0, "ms");

        Loaded warm;
        PluginChain warmMaster;
        t0 = nowMs();
        warm.tm->loadThumbnailCache(cacheFile, folder.getChildFile("Audio"));
        warm.load(projFile, &warmMaster);
        const double w = waitThumbnails(*warm.tm, 600.0);
        if (w >= 0) report("open.waveforms_cached_ms", "load .uta + waveforms (with cache)", nowMs() - t0, "ms");
    }

    // ── タイムラインの描画 ──
    if (o.draw)
    {
        std::printf("\n[Draw timeline, 1600x1000]\n");
        benchTimeline(*proj.tm, proj.settings, songEnd);
    }

    // ── 保存 ──
    std::printf("\n[Save project]\n");
    {
        ProjectManager::State s;
        proj.stateForSave(s, &engine.getMasterChain());
        auto saveFile = workDir.getChildFile("SaveTest.uta");
        t0 = nowMs();
        ProjectManager::save(saveFile, s);
        report("save.ms", "save .uta", nowMs() - t0, "ms");
    }

    // ── 再生の準備 ──
    std::printf("\n[Prepare playback]\n");
    engine.setAppSettings(proj.settings);
    t0 = nowMs();
    engine.audioDeviceAboutToStart(&device);
    report("prepare.device_start_ms", "device start (prepare effects, workers)", nowMs() - t0, "ms");
    t0 = nowMs();
    engine.preparePlayback(*proj.tm);
    report("prepare.first_ms", "first playback preparation", nowMs() - t0, "ms");
    t0 = nowMs();
    engine.preparePlayback(*proj.tm);
    report("prepare.rebuild_ms", "rebuild after an edit (files already open)", nowMs() - t0, "ms");
    std::printf("  (audio worker threads: %d)\n", engine.getAudioWorkerCount());

    // ── 再生 (オーディオスレッドの 1 ブロックあたりの処理時間) ──
    const double playFrom = std::min(songEnd * 0.25, std::max(0.0, songEnd - o.playSecs));
    std::printf("\n[Playback, %.0f s from %.1f s]\n", o.playSecs, playFrom);
    engine.setMulticoreAudioEnabled(true);
    engine.setDiskStreamingEnabled(true);
    reportPlay("play.default", "default (multicore + streaming)", measurePlayback(engine, o.block, o.playSecs, o.fast, playFrom));
    engine.setMulticoreAudioEnabled(false);
    reportPlay("play.single_core", "single core", measurePlayback(engine, o.block, o.playSecs, o.fast, playFrom));
    engine.setMulticoreAudioEnabled(true);
    engine.setDiskStreamingEnabled(false);
    reportPlay("play.no_streaming", "no disk streaming", measurePlayback(engine, o.block, o.playSecs, o.fast, playFrom));
    engine.setDiskStreamingEnabled(true);

    // ── 書き出し ──
    std::printf("\n[Export mixdown]\n");
    {
        juce::AudioBuffer<float> out;
        t0 = nowMs();
        engine.renderOfflineRange(0.0, songEnd, out);
        const double ms = nowMs() - t0;
        report("export.ms", "render the whole song", ms, "ms");
        report("export.speed", "speed (x real time)", ms > 0 ? songEnd * 1000.0 / ms : 0.0, "x");

        // 段階ごとの時間 (進み具合の棒の配分は、これを見て決めている)
        for (const bool mp3 : { false, true })
        {
            ExportEngine::Options opts;
            opts.file       = workDir.getChildFile(mp3 ? "export.mp3" : "export.wav");
            opts.format     = mp3 ? ExportEngine::Format::MP3 : ExportEngine::Format::WAV;
            opts.sampleRate = 44100.0;
            opts.endSec     = songEnd;
            double began[4] = {};
            ExportEngine::render(engine, opts, [&began](double, ExportEngine::Step step) { if (auto& at = began[(int) step]; at == 0.0) at = nowMs(); });
            began[3] = nowMs();
            const juce::String kind = mp3 ? "mp3" : "wav";
            const char* names[] = { "render", "finish", "write" };
            for (int i = 0; i < 3; ++i)
                report("export." + kind + "." + names[i] + "_ms", kind + ": " + names[i], began[i + 1] - began[i], "ms");
        }
    }

    // ── 取り込み (1 ファイル) ──
    std::printf("\n[Import one file]\n");
    {
        juce::File src;
        proj.tm->forEachAudioClip([&](AudioClip& c) { if (c.getFile().existsAsFile()) { src = c.getFile(); return false; } return true; });
        if (src.existsAsFile())
        {
            auto cache = workDir.getChildFile("ImportCache");
            cache.createDirectory();
            AudioFileImporter importer(proj.fmt);
            importer.getCacheFolderCb = [cache] { return cache; };
            std::unique_ptr<juce::AudioFormatReader> rd(proj.fmt.createReaderFor(src));
            const double srcSr = rd ? rd->sampleRate : kSr;
            const double srcLen = rd ? (double) rd->lengthInSamples / srcSr : 0.0;
            rd.reset();
            std::printf("  (%s, %.1f s, %.0f Hz, %.1f MB)\n", src.getFileName().toRawUTF8(), srcLen, srcSr,
                        (double) src.getSize() / (1024.0 * 1024.0));

            FileJob job;
            auto copy = cache.getChildFile("strip_copy.wav");
            t0 = nowMs();
            if (src.hasFileExtension("wav") && importer.copyStrippingMetadata(src, copy, job))
                report("import.copy_strip_ms", "copy into Audio/ (remove tags)", nowMs() - t0, "ms");

            t0 = nowMs();
            const double lufs = LufsMeter::measureFileSegment(src, proj.fmt, 0.0, 0.0);
            report("import.loudness_ms", "loudness measurement", nowMs() - t0, "ms");
            juce::ignoreUnused(lufs);

            const double otherSr = std::abs(srcSr - 44100.0) < 1.0 ? 48000.0 : 44100.0;
            t0 = nowMs();
            auto r = importer.importFile(src, otherSr, 32);
            if (r.success)
            {
                report("import.resample_ms", "sample-rate conversion to " + juce::String((int) otherSr) + " Hz",
                       nowMs() - t0, "ms");
                if (r.wasResampled) r.file.deleteFile();
            }
        }
        else
            std::printf("  (no audio file found)\n");
    }

    engine.audioDeviceStopped();
    engine.shutdown();

    if (o.json != juce::File())
    {
        juce::DynamicObject::Ptr obj = new juce::DynamicObject();
        for (auto& r : results) obj->setProperty(r.key, r.number);
        obj->setProperty("tracks", numTracks);
        obj->setProperty("clips", numClips);
        obj->setProperty("block", o.block);
        obj->setProperty("cpus", juce::SystemStats::getNumCpus());
        o.json.replaceWithText(juce::JSON::toString(juce::var(obj.get())));
        std::printf("\nWrote %s\n", o.json.getFullPathName().toRawUTF8());
    }
    if (synthetic && !o.keep) workDir.deleteRecursively();
    else if (synthetic) std::printf("Kept the test project in %s\n", workDir.getFullPathName().toRawUTF8());
    return 0;
}
