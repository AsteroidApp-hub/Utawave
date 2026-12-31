// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — ARA (クリップ単位) のユニットテスト
//
// ARA プラグイン (Melodyne 等) 無しで検証できる部分を固定する:
//   ・ClipAra の正規化 (空 ID は非適用・バイパスも消える)
//   ・Undo (ClipState / ClipsPropertyAction) が ARA の適用/バイパス/解除を往復する
//   ・分割 (ClipSplitAction / パンチインの左右分割) / レーンスナップショット / ClipAddAction /
//     トラック複製が ARA の印を引き継ぐ (複製トラックは ARA 用の ID を引き継がない)
//   ・.uta の保存/読み込み (araPlugin / araBypass / トラックの araUid・属性が無ければ非適用)
//   ・エンジン: ARA が鳴らすクリップを Utawave が二重に鳴らさない / バイパス中は Utawave が
//     元の音で鳴らす / 再生役の遅延が PDC に入る (偽の ExternalClipRenderer で検証)
//   ・AraMusicMath (テンポ表・拍子を ARA の quarter 位置へ変換)
//   ・プラグインの小節バーのクリック: 再生中は、押した所から再生を続ける
//   ・AraHost: ARA プラグインが一覧に無い時に落ちず、案内を 1 回だけ出す / 壊れた保存データ
//
// expect は ASCII。AudioFormatManager は各テストのローカル。

#include <JuceHeader.h>
#include <cmath>
#include "../Source/Audio/AudioEngine.h"
#include "../Source/Audio/ExternalClipRenderer.h"
#include "../Source/ARA/AraArchiveFile.h"
#include "../Source/ARA/AraControllers.h"
#include "../Source/ARA/AraHost.h"
#include "../Source/ARA/AraMusicMath.h"
#include "../Source/Edit/EditActions.h"
#include "../Source/Project/ProjectManager.h"
#include "../Source/Tracks/Track.h"
#include "../Source/Tracks/TrackManager.h"
#include "../Source/VST/PluginManager.h"

namespace
{
constexpr double kSR    = 48000.0;
constexpr int    kBlock = 512;

bool approxEq(double a, double b, double eps) { return std::abs(a - b) < eps; }

ClipAra makeAra(const juce::String& id, bool bypass = false)
{
    ClipAra a; a.pluginId = id; a.bypass = bypass; return a;
}

struct FakeDevice : public juce::AudioIODevice
{
    FakeDevice() : juce::AudioIODevice("FakeDevice", "FakeType") {}
    juce::StringArray getOutputChannelNames() override        { return { "L", "R" }; }
    juce::StringArray getInputChannelNames() override         { return {}; }
    juce::Array<double> getAvailableSampleRates() override    { return { kSR }; }
    juce::Array<int> getAvailableBufferSizes() override       { return { kBlock }; }
    int getDefaultBufferSize() override                       { return kBlock; }
    juce::String open(const juce::BigInteger&, const juce::BigInteger&, double, int) override { return {}; }
    void close() override {}
    bool isOpen() override { return true; }
    void start(juce::AudioIODeviceCallback*) override {}
    void stop() override {}
    bool isPlaying() override { return false; }
    juce::String getLastError() override { return {}; }
    int getCurrentBufferSizeSamples() override { return kBlock; }
    double getCurrentSampleRate() override { return kSR; }
    int getCurrentBitDepth() override { return 32; }
    juce::BigInteger getActiveOutputChannels() const override { juce::BigInteger b; b.setRange(0, 2, true); return b; }
    juce::BigInteger getActiveInputChannels() const override  { return {}; }
    int getOutputLatencyInSamples() override { return 0; }
    int getInputLatencyInSamples() override  { return 0; }
};

// ARA プラグインの代役: value を足すだけの再生役 (遅延も報告できる)
class FakeRenderer : public ExternalClipRenderer
{
public:
    FakeRenderer(float v, int lat) : value(v), latency(lat) {}
    void prepareIfNeeded(double sr, int bs) override { preparedSr = sr; preparedBs = bs; ++prepareCalls; }
    bool renderBlock(juce::AudioBuffer<float>& out, int n, juce::AudioPlayHead* ph) noexcept override
    {
        ++renderCalls;
        if (ph != nullptr)
            if (auto pos = ph->getPosition())
            {
                lastPlaying = pos->getIsPlaying();
                lastLooping = pos->getIsLooping();
                if (auto t = pos->getTimeInSeconds()) lastTimeSec = *t;
            }
        for (int c = 0; c < out.getNumChannels(); ++c)
            juce::FloatVectorOperations::add(out.getWritePointer(c), value, n);
        return true;
    }
    int getLatencySamples() const noexcept override { return latency; }
    void setOfflineRenderMode(bool offline, double, int) override
    {
        (offline ? offlineOnCalls : offlineOffCalls)++;
        isOffline = offline;
    }
    bool renderBlockOffline(juce::AudioBuffer<float>& out, int n, juce::AudioPlayHead* ph) override
    {
        ++offlineRenderCalls;
        if (! isOffline) return false;   // 非リアルタイムへ切り替えてから呼ぶ契約
        return renderBlock(out, n, ph);
    }

    int  offlineOnCalls { 0 }, offlineOffCalls { 0 }, offlineRenderCalls { 0 };
    bool isOffline { false };
    float value;
    int   latency;
    double preparedSr { 0.0 };
    int    preparedBs { 0 };
    int    prepareCalls { 0 };
    std::atomic<int> renderCalls { 0 };
    bool   lastPlaying { true };
    bool   lastLooping { false };
    double lastTimeSec { -1.0 };
};

bool writeMonoConstWav(const juce::File& f, int numSamples, float value)
{
    juce::AudioBuffer<float> b(1, numSamples);
    juce::FloatVectorOperations::fill(b.getWritePointer(0), value, numSamples);
    juce::WavAudioFormat waf;
    using SF = juce::AudioFormatWriterOptions::SampleFormat;
    auto wopts = juce::AudioFormatWriterOptions{}
                     .withSampleRate(kSR).withNumChannels(1)
                     .withBitsPerSample(32).withSampleFormat(SF::floatingPoint);
    f.getParentDirectory().createDirectory();
    f.deleteFile();
    auto fos = std::make_unique<juce::FileOutputStream>(f);
    if (! fos->openedOk()) return false;
    std::unique_ptr<juce::OutputStream> os = std::move(fos);
    std::unique_ptr<juce::AudioFormatWriter> w(waf.createWriterFor(os, wopts));
    return w != nullptr && w->writeFromAudioSampleBuffer(b, 0, numSamples);
}

// numBlocks 分コールバックを駆動し、L チャンネルをまとめて返す
std::vector<float> captureL(AudioEngine& engine, int numBlocks)
{
    std::vector<float> all;
    juce::AudioBuffer<float> out(2, kBlock);
    for (int b = 0; b < numBlocks; ++b)
    {
        out.clear();
        float* chans[2] = { out.getWritePointer(0), out.getWritePointer(1) };
        engine.audioDeviceIOCallbackWithContext(nullptr, 0, chans, 2, kBlock, {});
        all.insert(all.end(), out.getReadPointer(0), out.getReadPointer(0) + kBlock);
    }
    return all;
}

float maxAbs(const std::vector<float>& v, size_t from, size_t to)
{
    float m = 0.0f;
    for (size_t i = from; i < to && i < v.size(); ++i) m = juce::jmax(m, std::abs(v[i]));
    return m;
}
} // namespace

class AraTests : public juce::UnitTest
{
public:
    AraTests() : juce::UnitTest("ARA (clip-level)") {}

    void runTest() override
    {
        tempDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                      .getChildFile("UtawaveAraTest_" + juce::String::toHexString(juce::Random::getSystemRandom().nextInt64()));
        tempDir.deleteRecursively();
        tempDir.createDirectory();

        testClipAraNormalise();
        testUndoRoundTrip();
        testInheritedBySplitSnapshotAndAdd();
        testInheritedByPunchInSplit();
        testDuplicateTrack();
        testProjectRoundTrip();
        testEngineSkipsAraClips();
        testEngineBypassPlaysOriginal();
        testEngineRendererLatencyInPdc();
        testEngineStoppedTellsPosition();
        testExportUsesRenderer();
        testMusicMath();
        testRulerClicks();
        testRulerClicksOfVersion4();
        testHostWithoutAraPlugins();
        testRealPluginOptIn();
        testArchiveFile();
        testArchiveFolder();
        testScanFolderSettings();
        testSkippedPluginsCanBeRetried();
        testRealPluginArchiveOptIn();
        testRealPluginKeepsEditsOptIn();
        testAraRecheckOptIn();

        tempDir.deleteRecursively();
    }

private:
    juce::File tempDir;

    void testClipAraNormalise()
    {
        beginTest("ClipAra: empty id means not applied (bypass is dropped too)");
        expect(! ClipAra{}.isActive(), "default is inactive");
        expect(makeAra("x").isRendered(), "applied + not bypassed is rendered by the plug-in");
        expect(! makeAra("x", true).isRendered(), "bypassed is not rendered by the plug-in");

        juce::AudioFormatManager fmt; fmt.registerBasicFormats();
        juce::AudioThumbnailCache cache(4);
        Lane lane;
        auto* c = lane.addClip(juce::File("/tmp/ara_n.wav"), 0.0, 2.0, fmt, cache);
        c->setAra(makeAra({}, true));
        expect(! c->getAra().isActive() && ! c->getAra().bypass, "setAra with empty id stores nothing");
        c->setAra(makeAra("melodyne", true));
        expect(c->getAra() == makeAra("melodyne", true), "setAra stores id + bypass");
    }

    void testUndoRoundTrip()
    {
        beginTest("Undo never removes or re-adds ARA on the same file; render (file swap) is restored");
        juce::AudioFormatManager fmt; fmt.registerBasicFormats();
        juce::AudioThumbnailCache cache(8);
        Lane lane;
        const juce::File f("/tmp/ara_u.wav");
        auto* c = lane.addClip(f, 0.0, 2.0, fmt, cache);

        // ARA を掛ける前の移動 → ARA を掛ける → 移動を元に戻す: ARA は外れない
        auto m0 = ClipState::of(c);
        c->setStartPosition(1.0);
        auto m1 = ClipState::of(c);
        int changes = 0;
        EditActions::ClipsPropertyAction move({ m0 }, { m1 }, [&] { ++changes; }, nullptr);
        c->setAra(makeAra("melodyne"));
        move.undo();
        expect(approxEq(c->getStartPosition(), 0.0, 1e-9), "the move is undone");
        expect(c->getAra() == makeAra("melodyne"), "undoing an older edit keeps ARA");
        move.perform();
        expect(c->getAra() == makeAra("melodyne"), "redo also keeps ARA");

        // バイパス中の状態も元に戻すで変わらない
        c->setAra(makeAra("melodyne", true));
        move.undo();
        expect(c->getAra() == makeAra("melodyne", true), "bypass state is not touched by undo");
        c->setAra(makeAra("melodyne"));

        // レンダー相当 (ファイルの差し替え + ARA を外す): 元に戻すとファイルと ARA が戻る
        auto r0 = ClipState::of(c);
        c->setFile(juce::File("/tmp/ara_u_ara.wav"));
        c->setAra({});
        auto r1 = ClipState::of(c);
        EditActions::ClipsPropertyAction render({ r0 }, { r1 }, {}, nullptr);
        render.undo();
        expect(c->getFile() == f && c->getAra() == makeAra("melodyne"), "undo render -> original file with ARA");
        render.perform();
        expect(c->getFile() != f && ! c->getAra().isActive(), "redo render -> rendered file without ARA");

        // 分割の後に ARA を掛け、分割を元に戻しても ARA は残る (Redo でも)
        Lane lane2;
        auto* d = lane2.addClip(f, 0.0, 4.0, fmt, cache);
        EditActions::ClipSplitAction split(&lane2, d, 2.0, fmt, cache, {}, {});
        split.perform();
        for (auto& p : lane2.clips) p->setAra(makeAra("melodyne"));
        split.undo();
        expect(lane2.clips.size() == 1 && lane2.clips[0]->getAra() == makeAra("melodyne"),
               "undo split keeps the ARA applied to the pieces");
        split.perform();
        bool both = lane2.clips.size() == 2;
        for (auto& p : lane2.clips) both = both && p->getAra() == makeAra("melodyne");
        expect(both, "redo split keeps ARA on both pieces");

        // レーンのスナップショット (テイク採用等) を元に戻しても、同じファイルのクリップの ARA は残る
        Lane lane3;
        auto* e = lane3.addClip(f, 0.0, 4.0, fmt, cache);
        std::vector<ClipState> sb, sa;
        sb.push_back(ClipState::of(e));
        e->setDuration(3.0);
        sa.push_back(ClipState::of(e));
        EditActions::LaneSnapshotAction snap(&lane3, sb, sa, fmt, cache, {});
        lane3.clips[0]->setAra(makeAra("melodyne"));
        snap.undo();
        expect(lane3.clips.size() == 1 && lane3.clips[0]->getAra() == makeAra("melodyne"),
               "lane snapshot undo keeps ARA of the same file");
        expect(changes >= 2, "onChange fires");
    }

    void testInheritedBySplitSnapshotAndAdd()
    {
        beginTest("ARA mark survives split, lane snapshot and ClipAddAction");
        juce::AudioFormatManager fmt; fmt.registerBasicFormats();
        juce::AudioThumbnailCache cache(8);
        Lane lane;
        auto* c = lane.addClip(juce::File("/tmp/ara_s.wav"), 0.0, 4.0, fmt, cache);
        const auto ara = makeAra("melodyne", true);
        c->setAra(ara);

        EditActions::ClipSplitAction split(&lane, c, 1.5, fmt, cache, {}, {});
        split.perform();
        bool both = lane.clips.size() == 2;
        for (auto& p : lane.clips) both = both && p->getAra() == ara;
        expect(both, "both split pieces keep the ARA mark");

        std::vector<ClipState> before, after;
        for (auto& p : lane.clips) before.push_back(ClipState::of(p.get()));
        EditActions::LaneSnapshotAction snap(&lane, before, after, fmt, cache, {});
        snap.perform();
        snap.undo();
        bool restored = lane.clips.size() == 2;
        for (auto& p : lane.clips) restored = restored && p->getAra() == ara;
        expect(restored, "lane snapshot undo recreates clips with the ARA mark");

        ClipState prm;
        prm.file = juce::File("/tmp/ara_s.wav"); prm.startPos = 8.0; prm.duration = 1.0; prm.ara = ara;
        EditActions::ClipAddAction add(&lane, prm, fmt, cache, {});
        add.perform();
        expect(lane.clips.back()->getAra() == ara, "ClipAddAction applies params.ara (copy/paste/duplicate)");
    }

    void testInheritedByPunchInSplit()
    {
        beginTest("punch-in split: the right piece keeps the ARA mark, the new take does not get it");
        juce::AudioFormatManager fmt; fmt.registerBasicFormats();
        TrackManager tm(fmt);
        auto* t = tm.addTrack();
        const juce::File f("/tmp/ara_punch.wav");
        auto* existing = t->addClip(f, 0.0, 4.0);
        existing->setAra(makeAra("melodyne"));
        auto* nc = t->addClip(juce::File("/tmp/ara_newtake.wav"), 1.0, 2.0);
        t->trimAndCrossfadeOnLane0(nc, 1.0, 2.0);

        int araPieces = 0;
        for (auto& c : t->getLane(0)->clips)
            if (c.get() != nc && c->getAra() == makeAra("melodyne")) ++araPieces;
        expect(araPieces == 2, "left and right pieces both keep ARA");
        expect(! nc->getAra().isActive(), "the new recording is not ARA");
    }

    void testDuplicateTrack()
    {
        beginTest("duplicateTrack copies the ARA mark but not the track's ARA id");
        juce::AudioFormatManager fmt; fmt.registerBasicFormats();
        TrackManager tm(fmt);
        auto* t = tm.addTrack();
        auto* c = t->addClip(juce::File("/tmp/ara_dup.wav"), 0.0, 2.0);
        c->setAra(makeAra("melodyne", true));
        const auto uid = t->ensureAraUid();
        expect(uid.isNotEmpty(), "uid is issued");
        expect(t->ensureAraUid() == uid, "uid is stable");

        auto* d = tm.duplicateTrack(tm.indexOf(t));
        expect(d != nullptr, "duplicated");
        if (d == nullptr) return;
        expect(d->getLane(0)->clips.size() == 1
               && d->getLane(0)->clips[0]->getAra() == makeAra("melodyne", true), "clip ARA copied");
        expect(d->getAraUid().isEmpty(), "duplicate gets its own ARA id later (edits are per track)");
    }

    void testProjectRoundTrip()
    {
        beginTest(".uta save/load keeps araPlugin / araBypass and the track ARA id");
        auto projDir = tempDir.getChildFile("Proj");
        auto wav = projDir.getChildFile("Audio").getChildFile("vox.wav");
        expect(writeMonoConstWav(wav, (int) kSR, 0.25f), "write wav");
        auto projFile = projDir.getChildFile("Proj.uta");

        juce::AudioFormatManager fmtA; fmtA.registerBasicFormats();
        TrackManager tmA(fmtA);
        auto* t = tmA.addTrack("Vox");
        auto* a = t->addClip(wav, 0.0, 0.5);
        auto* b = t->addClip(wav, 0.5, 0.5);
        auto* plain = t->addClip(wav, 1.0, 0.5);
        a->setAra(makeAra("VST3-Melodyne-abc"));
        b->setAra(makeAra("VST3-Melodyne-abc", true));
        juce::ignoreUnused(plain);
        const auto uid = t->ensureAraUid();

        AppSettings set;
        std::vector<Marker> markers;
        double bpm = 120, ls = 0, le = 0, head = 0, ppb = 100;
        bool la = false;
        ProjectManager::State sA;
        sA.trackManager = &tmA; sA.appSettings = &set; sA.markers = &markers; sA.bpm = &bpm;
        sA.loopStartSecs = &ls; sA.loopEndSecs = &le; sA.loopActive = &la; sA.playheadSecs = &head;
        sA.pixelsPerBeat = &ppb; sA.pluginManager = nullptr; sA.masterChain = nullptr;
        expect(ProjectManager::save(projFile, sA), "save");

        juce::AudioFormatManager fmtB; fmtB.registerBasicFormats();
        TrackManager tmB(fmtB);
        std::vector<juce::String> missing;
        ProjectManager::State sB = sA;
        sB.trackManager = &tmB; sB.missingFiles = &missing;
        expect(ProjectManager::load(projFile, sB), "load");
        expect(tmB.getTrackCount() == 1, "one track");
        if (tmB.getTrackCount() != 1) return;
        auto* tb = tmB.getTrack(0);
        expect(tb->getAraUid() == uid, "track ARA id restored");
        auto& clips = tb->getLane(0)->clips;
        expect(clips.size() == 3, "three clips");
        if (clips.size() != 3) return;
        expect(clips[0]->getAra() == makeAra("VST3-Melodyne-abc"), "applied clip restored");
        expect(clips[1]->getAra() == makeAra("VST3-Melodyne-abc", true), "bypassed clip restored");
        expect(! clips[2]->getAra().isActive(), "plain clip stays plain");

        // ARA 属性が無い (= 旧プロジェクト) なら非適用
        auto xml = juce::XmlDocument::parse(projFile);
        expect(xml != nullptr, "parse");
        if (xml == nullptr) return;
        expect(xml->toString().contains("araPlugin"), "attribute written");
    }

    struct Scene
    {
        juce::AudioFormatManager fmt;
        std::unique_ptr<TrackManager> tm;
        FakeDevice device;
        AudioEngine engine;
        Scene() { fmt.registerBasicFormats(); tm = std::make_unique<TrackManager>(fmt); }
        Track* addConstTrack(const juce::File& wav, double dur)
        {
            auto* t = tm->addTrack({}, false);
            auto* c = t->addClip(wav, 0.0, dur);
            c->setFadeInSecs(0.0); c->setFadeOutSecs(0.0);
            t->setVolume(0.0f); t->setPan(0.0f);
            return t;
        }
        void start()
        {
            engine.audioDeviceAboutToStart(&device);
            engine.preparePlayback(*tm);
            engine.setPosition(0.0);
        }
    };

    void testEngineSkipsAraClips()
    {
        beginTest("engine: an ARA clip is played by the renderer only (no double playback)");
        auto wav = tempDir.getChildFile("eng_a.wav");
        expect(writeMonoConstWav(wav, (int) kSR * 2, 0.5f), "write");

        Scene s;
        auto* t = s.addConstTrack(wav, 1.0);
        t->getLane(0)->clips[0]->setAra(makeAra("fake"));
        auto r = std::make_shared<FakeRenderer>(0.125f, 0);
        t->setClipRenderer(r);
        s.start();
        expect(r->prepareCalls > 0 && approxEq(r->preparedSr, kSR, 1e-9) && r->preparedBs == kBlock,
               "renderer prepared with the device rate / block size");
        s.engine.play();
        auto out = captureL(s.engine, 8);
        expect(r->renderCalls.load() > 0, "renderer is called while playing");
        // 0.5 (ホストが鳴らした元の音) が混ざっていれば 0.625 になる
        expect(approxEq(maxAbs(out, 0, out.size()), 0.125, 1e-4), "only the renderer output is heard");

        // 再生役が無い (= 同期前) なら Utawave が元の音で鳴らす (無音にしない)
        Scene s2;
        auto* t2 = s2.addConstTrack(wav, 1.0);
        t2->getLane(0)->clips[0]->setAra(makeAra("fake"));
        s2.start();
        s2.engine.play();
        auto out2 = captureL(s2.engine, 4);
        expect(approxEq(maxAbs(out2, 0, out2.size()), 0.5, 1e-4), "no renderer yet -> original audio");
    }

    void testEngineBypassPlaysOriginal()
    {
        beginTest("engine: a bypassed ARA clip is played by Utawave from the original file");
        auto wav = tempDir.getChildFile("eng_b.wav");
        expect(writeMonoConstWav(wav, (int) kSR * 2, 0.5f), "write");

        Scene s;
        auto* t = s.addConstTrack(wav, 1.0);
        t->getLane(0)->clips[0]->setAra(makeAra("fake", true));
        // バイパス中のクリップは本物の ARA では renderer から外れて無音なので、0 を足す代役
        auto r = std::make_shared<FakeRenderer>(0.0f, 0);
        t->setClipRenderer(r);
        s.start();
        s.engine.play();
        auto out = captureL(s.engine, 4);
        expect(approxEq(maxAbs(out, 0, out.size()), 0.5, 1e-4), "original audio is heard");
    }

    void testEngineRendererLatencyInPdc()
    {
        beginTest("engine: the renderer's latency is compensated on other tracks (PDC)");
        auto wav = tempDir.getChildFile("eng_c.wav");
        expect(writeMonoConstWav(wav, (int) kSR * 2, 0.5f), "write");
        constexpr int lat = 1024;

        Scene s;
        auto* araTrack = s.addConstTrack(wav, 1.0);
        araTrack->getLane(0)->clips[0]->setAra(makeAra("fake"));
        araTrack->setClipRenderer(std::make_shared<FakeRenderer>(0.0f, lat));
        s.addConstTrack(wav, 1.0);   // 普通のトラック (ARA の遅延ぶん後ろへ揃えられる)
        s.start();
        s.engine.play();
        auto out = captureL(s.engine, 6);
        expect(maxAbs(out, 0, lat - 8) < 1.0e-6f, "plain track is delayed by the renderer latency");
        expect(approxEq(maxAbs(out, lat + 8, out.size()), 0.5, 1e-4), "then plays normally");
    }

    void testEngineStoppedTellsPosition()
    {
        beginTest("engine: while stopped the renderer still runs and sees the current position (not playing)");
        auto wav = tempDir.getChildFile("eng_d.wav");
        expect(writeMonoConstWav(wav, (int) kSR * 2, 0.5f), "write");

        Scene s;
        auto* t = s.addConstTrack(wav, 1.0);
        t->getLane(0)->clips[0]->setAra(makeAra("fake"));
        auto r = std::make_shared<FakeRenderer>(0.0f, 0);
        t->setClipRenderer(r);
        s.start();
        s.engine.play();
        captureL(s.engine, 4);
        expect(r->lastPlaying, "playing while playing");
        s.engine.stop();
        s.engine.setPosition(0.25);   // 停止後に戻った位置
        const int before = r->renderCalls.load();
        auto out = captureL(s.engine, 2);
        expect(r->renderCalls.load() > before, "renderer is called while stopped");
        expect(! r->lastPlaying, "stopped transport is reported");
        expect(approxEq(r->lastTimeSec, 0.25, 1e-6), "the returned position is reported");
        expect(maxAbs(out, 0, out.size()) < 1.0e-6f, "stopped: the original clip is not played");

        t->setMuted(true);
        s.engine.setPosition(0.5);
        captureL(s.engine, 1);
        expect(approxEq(r->lastTimeSec, 0.5, 1e-6), "muted track still gets the position");

        // ループ状態は停止中も伝える (渡さないとプラグインは「いつもオフ」と見て、
        // 解除の操作を「オンにする」依頼として返してくる)
        expect(! r->lastLooping, "no loop -> not looping");
        s.engine.setLoopRange(0.2, 0.8, true);
        captureL(s.engine, 1);
        expect(r->lastLooping, "stopped: an active loop is reported");
        s.engine.setLoopRange(0.2, 0.8, false);
        captureL(s.engine, 1);
        expect(! r->lastLooping, "stopped: a turned-off loop is reported");
    }

    void testExportUsesRenderer()
    {
        beginTest("export: ARA clips are written from the renderer (offline mode), Pre and Post fader");
        auto wav = tempDir.getChildFile("eng_e.wav");
        expect(writeMonoConstWav(wav, (int) kSR * 2, 0.5f), "write");

        Scene s;
        auto* t = s.addConstTrack(wav, 1.0);
        t->getLane(0)->clips[0]->setAra(makeAra("fake"));
        auto r = std::make_shared<FakeRenderer>(0.125f, 0);
        t->setClipRenderer(r);
        s.start();

        for (const bool pre : { false, true })
        {
            juce::AudioBuffer<float> out;
            s.engine.renderOfflineRange(0.0, 0.5, out, {}, {}, pre);
            float peak = 0.0f, low = 1.0f;
            for (int i = 0; i < out.getNumSamples(); ++i)
            {
                peak = juce::jmax(peak, std::abs(out.getSample(0, i)));
                low  = juce::jmin(low,  std::abs(out.getSample(0, i)));
            }
            // 0.5 (元の音) が混ざれば 0.625、再生役が書き出しで呼ばれなければ 0
            expect(approxEq(peak, 0.125, 1e-4) && approxEq(low, 0.125, 1e-4),
                   juce::String(pre ? "pre" : "post") + ": only the renderer output is exported");
        }
        expect(r->offlineRenderCalls > 0, "renderer used on the export thread path");
        expect(r->offlineOnCalls == 2 && r->offlineOffCalls == 2 && ! r->isOffline,
               "switched to offline for each export and back to realtime afterwards");

        // 書き出しフラグ中は audio thread が再生役に触らない (同じインスタンスの二重処理を防ぐ)
        s.engine.play();
        const int before = r->renderCalls.load();
        s.engine.setOfflineRenderActiveForTests(true);
        captureL(s.engine, 2);
        expect(r->renderCalls.load() == before, "audio thread leaves the renderer alone during export");
        s.engine.setOfflineRenderActiveForTests(false);
        captureL(s.engine, 2);
        expect(r->renderCalls.load() > before, "and uses it again afterwards");
    }

    void testMusicMath()
    {
        beginTest("AraMusicMath: tempo map and bar signatures in quarters");
        AppSettings s;
        s.initialBpm = 120.0;
        auto t = AraMusicMath::tempoMap(s);
        expect(t.size() == 2, "constant tempo -> 2 points");
        expect(approxEq(t[0].timeSec, 0.0, 1e-12) && approxEq(t[0].quarters, 0.0, 1e-12), "starts at 0");
        expect(approxEq(t[1].timeSec, 0.5, 1e-9) && approxEq(t[1].quarters, 1.0, 1e-9), "120 bpm: 1 quarter per 0.5 s");

        s.bpmChanges = { { 4.0, 60.0 } };   // 4 秒 (= 8 拍) から 60 bpm
        t = AraMusicMath::tempoMap(s);
        expect(t.size() == 3, "one change -> 3 points");
        expect(approxEq(t[1].timeSec, 4.0, 1e-9) && approxEq(t[1].quarters, 8.0, 1e-9), "change point");
        expect(approxEq(t[2].timeSec, 5.0, 1e-9) && approxEq(t[2].quarters, 9.0, 1e-9), "last tempo = 60 bpm");
        for (size_t i = 1; i < t.size(); ++i)
            expect(t[i].timeSec > t[i - 1].timeSec && t[i].quarters > t[i - 1].quarters, "strictly increasing");

        s.bpmChanges = { { 0.0, 90.0 } };   // 曲頭の変化点は重複させない
        t = AraMusicMath::tempoMap(s);
        expect(t.size() == 2, "change at 0 does not duplicate the first point");

        AppSettings m;
        m.meterNumerator = 4; m.meterDenominator = 4;
        m.meterChanges = { { 2, 3, 4 }, { 4, 6, 8 } };   // bar3 から 3/4, bar5 から 6/8
        auto bars = AraMusicMath::barSignatures(m);
        expect(bars.size() == 3, "initial + two changes");
        expect(bars[0].numerator == 4 && approxEq(bars[0].quarters, 0.0, 1e-12), "4/4 at 0");
        expect(bars[1].numerator == 3 && approxEq(bars[1].quarters, 8.0, 1e-12), "3/4 after two 4/4 bars");
        expect(bars[2].numerator == 6 && bars[2].denominator == 8 && approxEq(bars[2].quarters, 14.0, 1e-12),
               "6/8 after two 3/4 bars (1 beat = 1 quarter in Utawave)");
    }

    // Melodyne 5.4.2 が実際に送ってきた順番 (小節バーは押すたびに位置、2 回目は停止も。音符の画面は停止から)
    void testRulerClicks()
    {
       #if UTAWAVE_ARA_ENABLED && JUCE_PLUGINHOST_ARA
        beginTest("ruler clicks in the plug-in: playback goes on from there, a real stop still stops");
        bool playing = true; double pos = 0.0; int starts = 0;
        auto host = std::make_shared<AraHost::TransportRequests>();
        host->seek = [&](double t) { pos = t; };
        host->play = [&] { playing = true; ++starts; };
        host->stop = [&] { playing = false; };
        AraPlaybackRequests plugin(host, false);
        const auto deliver = [] { juce::MessageManager::getInstance()->runDispatchLoopUntil(40); };

        plugin.requestStopPlayback(); plugin.requestSetPlaybackPosition(3.0); deliver();
        expect(! playing && pos == 3.0, "double click on the notes stops");

        juce::Thread::sleep(1050);
        playing = true;
        plugin.requestSetPlaybackPosition(5.0); deliver();
        expect(playing && pos == 5.0, "one click");
        pos = 5.1;
        plugin.requestStopPlayback(); plugin.requestSetPlaybackPosition(5.0); deliver();
        expect(playing && pos == 5.0, "second click: plays on from there");
        plugin.requestStopPlayback(); plugin.requestSetPlaybackPosition(6.0); deliver();
        expect(playing && pos == 6.0, "and so does every quick click after it");

        juce::Thread::sleep(1050);
        plugin.requestStopPlayback(); deliver();
        expect(! playing, "a stop that does not follow a click");
        plugin.requestSetPlaybackPosition(7.0); deliver();
        expect(! playing && pos == 7.0, "one click while stopped only moves");
        plugin.requestSetPlaybackPosition(7.0); plugin.requestStartPlayback(); deliver();
        expect(playing && pos == 7.0 && starts == 1, "double click while stopped starts");

        host.reset();
        plugin.requestSetPlaybackPosition(1.0); plugin.requestStartPlayback(); deliver();
        expect(pos == 7.0 && starts == 1, "nothing after the host is gone");
       #endif
    }

    // Melodyne 4.2.4 (Windows) が実際に送ってきた順番 (小節バーは 1 回目から停止と位置、音符の画面のダブルクリックは停止だけ)
    void testRulerClicksOfVersion4()
    {
       #if UTAWAVE_ARA_ENABLED && JUCE_PLUGINHOST_ARA
        beginTest("ruler clicks in Melodyne 4: the first click also comes with a stop");
        juce::PluginDescription d;
        const auto stopsFirst = [&](const char* name, const char* version) { d.name = name; d.version = version; return AraPlaybackRequests::stopsBeforeMoving(d); };
        expect(stopsFirst("Melodyne", "4.2.4") && ! stopsFirst("Melodyne", "5.4.2") && ! stopsFirst("Another", "4.0"), "only that version");

        bool playing = true; double pos = 0.0;
        auto host = std::make_shared<AraHost::TransportRequests>();
        host->seek = [&](double t) { pos = t; };
        host->play = [&] { playing = true; };
        host->stop = [&] { playing = false; };
        AraPlaybackRequests plugin(host, true);
        const auto deliver = [] { juce::MessageManager::getInstance()->runDispatchLoopUntil(40); };

        plugin.requestStopPlayback(); plugin.requestSetPlaybackPosition(3.0); deliver();
        expect(playing && pos == 3.0, "one click: plays on from there");
        plugin.requestStopPlayback(); plugin.requestSetPlaybackPosition(3.0); plugin.requestStartPlayback(); deliver();
        expect(playing && pos == 3.0, "double click as well");

        juce::Thread::sleep(1050);
        plugin.requestStopPlayback(); deliver();
        expect(! playing && pos == 3.0, "double click on the notes stops");
        plugin.requestSetPlaybackPosition(5.0); deliver();
        expect(! playing && pos == 5.0, "one click while stopped only moves");
       #endif
    }

    void testHostWithoutAraPlugins()
    {
        beginTest("AraHost: no ARA plug-in installed -> no crash, one notice, original audio stays");
        juce::AudioFormatManager fmt; fmt.registerBasicFormats();
        TrackManager tm(fmt);
        PluginManager pm;
        AraHost host(pm, tm);

        expect(AraHost::isCompiledIn() || host.getAraPlugins().empty(), "stub build lists nothing");
        auto* t = tm.addTrack();
        auto* c = t->addClip(juce::File("/tmp/ara_host.wav"), 0.0, 1.0);
        c->setAra(makeAra("VST3-NotInstalled-123"));

        int errors = 0;
        host.onError = [&](const juce::String&) { ++errors; };
        AppSettings set;
        const bool changed1 = host.sync(set, kSR, kBlock);
        const bool changed2 = host.sync(set, kSR, kBlock);
        expect(! changed1 && ! changed2, "nothing to attach");
        expect(t->getClipRenderer() == nullptr, "track keeps playing the original audio");
        expect(host.getEditorInstance(t) == nullptr, "no editor instance");
        if (AraHost::isCompiledIn())
            expect(errors == 1, "the notice is shown once, not every tick");

        // 壊れた / 無関係な保存データを読んでも落ちない
        auto araDir = tempDir.getChildFile("ARA");
        araDir.createDirectory();
        araDir.getChildFile("junk.araarchive").replaceWithText("not an archive");
        {
            juce::MemoryOutputStream o;
            o.writeString("UTAWAVE-ARA-1");
            o.writeString("VST3-NotInstalled-123");
            o.writeString("id");
            o.writeInt64(1 << 30);   // 実データより大きいサイズ
            o.writeString("x");
            araDir.getChildFile("trunc.araarchive").replaceWithData(o.getData(), o.getDataSize());
        }
        host.loadArchives(araDir);
        host.sync(set, kSR, kBlock);
        expect(host.saveArchives(tempDir.getChildFile("ARA_out")), "save with no documents is ok");
        {
            juce::String rerr;
            auto* clip0 = t->getLane(0)->clips[0].get();
            const auto outF = tempDir.getChildFile("no_render.wav");
            expect(! host.renderClipToFile(t, clip0, outF, kSR, kBlock, rerr) && rerr.isNotEmpty()
                   && ! outF.existsAsFile(), "render without a plug-in fails with a message, no file");
            expect(! host.isAnalysisPending(), "nothing to analyse");
        }
        host.clear();
        host.clear();
        expect(true, "clear twice is safe");
    }

    // 本物の ARA プラグインでの結合確認 (手元専用・CI では動かない)。
    //   UTAWAVE_ARA_PLUGIN=/Library/Audio/Plug-Ins/VST3/Melodyne.vst3 UtawaveTests
    // プラグインが音声を読みに来るか・解析が終わるか・再生で音が出るかを見る。
    // 以前のバージョンで「ARA 非対応」のまま登録された項目を、裏の読み直しが直すか
    void testAraRecheckOptIn()
    {
        const auto path = juce::SystemStats::getEnvironmentVariable("UTAWAVE_ARA_PLUGIN", {});
        if (path.isEmpty() || ! AraHost::isCompiledIn()) return;
        beginTest("ARA recheck (opt-in): an old list entry without the ARA flag gets it back");

        // 一覧の保存先は一時ファイルへ (実ユーザーの一覧を触らない)。
        // initialise は呼ばない (別プロセススキャナ = 自分自身の起動を避ける。読み直しはその場で読む)
        const auto store = tempDir.getChildFile("plugin_list_recheck.xml");
        PluginManager::setStoreFileOverrideForTests(store);
        struct Restore { ~Restore() { PluginManager::setStoreFileOverrideForTests({}); } } restore;

        juce::VST3PluginFormat vst3;
        juce::OwnedArray<juce::PluginDescription> found;
        vst3.findAllTypesForFile(found, path);
        if (found.isEmpty()) { expect(false, "plug-in found"); return; }
        auto old = *found[0];
        old.hasARAExtension = false;   // 以前のバージョンのスキャン結果

        PluginManager pm;
        juce::addDefaultFormatsToManager(pm.getFormatManager());
        pm.getKnownPluginListRW().addType(old);
        bool done = false, completed = false;
        int  count = -1;
        pm.startAraRecheck([&](int n, bool c) { done = true; count = n; completed = c; });
        for (int i = 0; i < 1200 && ! done; ++i)   // 最大 ~60 秒
            juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
        expect(done && completed, "recheck finished");
        expect(count == 1, "one entry fixed: " + juce::String(count));
        bool flagged = false;
        for (const auto& d : pm.getKnownPluginList().getTypes())
            if (d.isDuplicateOf(old)) flagged = d.hasARAExtension;
        expect(flagged, "the entry now reports ARA");
        expect(pm.getKnownPluginList().getBlacklistedFiles().isEmpty(), "nothing blacklisted");

        // 保存された一覧にも反映されている
        PluginManager pm2;
        juce::addDefaultFormatsToManager(pm2.getFormatManager());
        pm2.load();
        bool saved = false;
        for (const auto& d : pm2.getKnownPluginList().getTypes())
            if (d.isDuplicateOf(old)) saved = d.hasARAExtension;
        expect(saved, "saved to the plug-in list");

        // もう印が付いているので 2 回目は何もしない
        done = false; count = -1;
        pm2.startAraRecheck([&](int n, bool c) { done = true; count = n; completed = c; });
        for (int i = 0; i < 200 && ! done; ++i)
            juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
        expect(done && completed && count == 0, "second run has nothing to do");
    }

    // ── 本物の ARA プラグインで: 解析の再利用 / 保存データの中身 / 中身が変わったファイル (opt-in) ──
    static int statNum(const juce::String& status, const juce::String& key)
    {
        return status.fromFirstOccurrenceOf(key + "=", false, false).getIntValue();
    }

    // 倍音を持つ音を並べた「歌に近い」モノ WAV (notes の音を等分に並べる)
    void writeVoxWav(const juce::File& f, double secs, std::initializer_list<double> notes)
    {
        const std::vector<double> ns(notes);
        const int n = (int) (kSR * secs);
        juce::AudioBuffer<float> b(1, n);
        double ph = 0.0;
        for (int i = 0; i < n; ++i)
        {
            const double fr = ns[(size_t) juce::jmin((int) ns.size() - 1, i / (n / (int) ns.size()))];
            ph += juce::MathConstants<double>::twoPi * fr / kSR;
            double v = 0.0;
            for (int h = 1; h <= 6; ++h) v += std::sin(ph * h) / h;
            const double env = std::min(1.0, std::min(i, n - i) / (kSR * 0.02));
            b.setSample(0, i, (float) (0.25 * v * env));
        }
        juce::WavAudioFormat waf;
        using SF = juce::AudioFormatWriterOptions::SampleFormat;
        f.deleteFile();
        std::unique_ptr<juce::OutputStream> os = std::make_unique<juce::FileOutputStream>(f);
        std::unique_ptr<juce::AudioFormatWriter> w(waf.createWriterFor(os, juce::AudioFormatWriterOptions{}
            .withSampleRate(kSR).withNumChannels(1).withBitsPerSample(32).withSampleFormat(SF::floatingPoint)));
        if (w != nullptr) w->writeFromAudioSampleBuffer(b, 0, n);
    }

    // 保存ファイル (v2) の見出し: 音声ソースの persistentID 一覧と修正の数
    static bool readArchiveHeader(const juce::File& f, juce::StringArray& sources, int& numMods)
    {
        juce::MemoryBlock mb;
        if (! f.loadFileAsData(mb)) return false;
        juce::MemoryInputStream in(mb, false);
        if (in.readString() != "UTAWAVE-ARA-2") return false;
        in.readString(); in.readString();
        const int ns = in.readInt();
        for (int i = 0; i < ns; ++i) { sources.add(in.readString()); in.readInt64(); }
        numMods = in.readInt();
        return true;
    }

    // スキャンする場所の追加がプラグイン一覧を消さない / 一覧の保存が追加した場所を消さない
    void testScanFolderSettings()
    {
        beginTest("plug-in list and scan folders do not overwrite each other");
        auto dir = tempDir.getChildFile("plugin_store"); dir.createDirectory();
        const auto store = dir.getChildFile("plugin_list.xml");
        const auto settingsFile = dir.getChildFile("plugin_settings.xml");
        PluginManager::setStoreFileOverrideForTests(store);
        struct Restore { ~Restore() { PluginManager::setStoreFileOverrideForTests({}); } } restore;

        juce::PluginDescription d;
        d.name = "Some EQ"; d.pluginFormatName = "VST3"; d.fileOrIdentifier = "/tmp/SomeEQ.vst3"; d.uniqueId = 7;
        const juce::FileSearchPath folders("/tmp/My Plugins;/tmp/More");
        auto listed = [&] { PluginManager m; m.load(); return m.getKnownPluginList().getNumTypes(); };
        auto saved  = [&] { PluginManager m; return m.getSearchPathsForFormat("VST3").toString(); };
        {
            PluginManager pm;
            pm.getKnownPluginListRW().addType(d);
            pm.save();
            pm.setSearchPathsForFormat("VST3", folders);
            expectEquals(listed(), 1, "adding a folder keeps the plug-in list");
            expectEquals(saved(), folders.toString(), "the folder is remembered");
            pm.save();   // スキャンの後の保存
            expectEquals(saved(), folders.toString(), "and still is after the list is saved again");
            expectEquals(listed(), 1, "with the list intact");
        }

        // 以前の版が一覧のファイルを場所の設定で上書きした状態 → 追加した場所は引き継ぐ
        settingsFile.copyFileTo(store);
        settingsFile.deleteFile();
        expectEquals(saved(), folders.toString(), "folders stored by an older version are taken over");
        expect(settingsFile.existsAsFile(), "in their own file");
    }

    // スキャン中に落ちた・応答が無かったプラグインは一覧に入れず、保存もされる。「全て再スキャン」で
    // もう一度試せる (以前は除外を解く方法が無く、更新しても二度と使えなかった)
    void testSkippedPluginsCanBeRetried()
    {
        beginTest("plug-ins that failed to scan are named, and a full rescan tries them again");
        auto dir = tempDir.getChildFile("plugin_retry"); dir.createDirectory();
        PluginManager::setStoreFileOverrideForTests(dir.getChildFile("plugin_list.xml"));
        struct Restore { ~Restore() { PluginManager::setStoreFileOverrideForTests({}); } } restore;
        const auto bad = dir.getChildFile("Slow Licence.vst3"), good = dir.getChildFile("Good.vst3"), gone = dir.getChildFile("Gone.vst3");
        bad.create(); good.create();
        auto describe = [](const juce::File& f, int id)
        {
            juce::PluginDescription d;
            d.name = f.getFileNameWithoutExtension(); d.pluginFormatName = "VST3"; d.fileOrIdentifier = f.getFullPathName(); d.uniqueId = id;
            return d;
        };
        {
            PluginManager pm;
            pm.getKnownPluginListRW().addType(describe(good, 1));
            pm.getKnownPluginListRW().addType(describe(gone, 2));
            pm.getKnownPluginListRW().addToBlacklist(bad.getFullPathName());
            pm.getKnownPluginListRW().addToBlacklist(gone.getFullPathName());
            pm.save();
        }
        PluginManager pm;
        pm.load();
        expectEquals(pm.getSkippedPluginNames().joinIntoString(","), juce::String("Slow Licence"), "named (only what is still installed)");
        // スキャン中にアプリごと終了した時の記録。次のスキャンの始めに除外へ入る
        PluginManager::getDeadMansPedalFile().replaceWithText(good.getFullPathName());
        pm.prepareFullRescan();
        expect(pm.getKnownPluginList().getBlacklistedFiles().isEmpty(), "nothing is excluded any more");
        expect(! PluginManager::getDeadMansPedalFile().existsAsFile(), "and nothing goes back in when the scan starts");
        expectEquals(pm.getKnownPluginList().getNumTypes(), 1, "uninstalled plug-ins leave the list");
        expect(pm.getSkippedPluginNames().isEmpty());
    }

    void testArchiveFile()
    {
        beginTest("archive file: kept parts survive a round trip, old and damaged files are handled");
        using namespace AraArchiveFile;
        auto bytes = [](const char* t) { return juce::MemoryBlock(t, std::strlen(t)); };
        const auto a = writeCore("plug", "doc.1", { { "src:a.wav", 11 } }, { "mod:u:a.wav" }, bytes("AAAA"));
        const auto b = writeCore("plug", "doc.1", { { "src:b.wav", 22 }, { "src:a.wav", 11 } },
                                 { "mod:u:b.wav", "mod:u:a.wav" }, bytes("BBBBBB"));

        Contents c;
        expect(parse(combine({ a }), c), "a file without kept parts");
        expect(combine({ a }) == a, "it is the same bytes as before the kept parts were introduced");
        expect(c.pluginId == "plug" && c.entries.size() == 1 && c.entries[0].hasMeta, "main part only");
        expect(c.entries[0].archiveId == "doc.1" && c.entries[0].data == bytes("AAAA"), "main data");
        expect(c.entries[0].sourceSigs.at("src:a.wav") == 11 && c.entries[0].modIds.count("mod:u:a.wav") == 1, "ids");

        const auto both = combine({ a, b });
        Contents d;
        expect(parse(both, d) && d.entries.size() == 2, "main + kept");
        if (d.entries.size() == 2)
        {
            expect(d.entries[1].data == bytes("BBBBBB") && d.entries[1].core == b, "the kept part is unchanged");
            expect(d.entries[0].core == a, "the main part does not carry the kept parts with it");
        }
        expect(d.raw == both, "raw bytes are available to write back as is");

        // 載っていない修正を含む分だけを残す。新しい方にあれば古い方は要らない
        expect(coresToKeep(d.entries, {}).empty(), "nothing is kept when nothing is missing");
        auto keep = coresToKeep(d.entries, { "mod:u:b.wav" });
        expect(keep.size() == 1 && keep[0] == b, "only the part with the missing edit is kept");
        keep = coresToKeep(d.entries, { "mod:u:a.wav" });
        expect(keep.size() == 1 && keep[0] == a, "the newest part wins");
        expect(coresToKeep(d.entries, { "mod:u:zzz.wav" }).empty(), "unknown edits keep nothing");

        // 壊れたファイル: 途中で切れた預かり分は無視して本体を使う / 本体が切れていれば読まない
        Contents e;
        expect(parse(juce::MemoryBlock(both.getData(), both.getSize() - 5), e) && e.entries.size() == 1,
               "a cut kept part does not lose the main part");
        expect(! parse(juce::MemoryBlock(a.getData(), a.getSize() - 1), e), "a cut main part is rejected");
        expect(! parse(bytes("not an archive"), e) && ! parse({}, e), "garbage is rejected");

        // 形式 1 (照合用の情報なし)
        juce::MemoryOutputStream v1;
        v1.writeString("UTAWAVE-ARA-1"); v1.writeString("plug"); v1.writeString("doc.0");
        v1.writeInt64(3); v1.write("old", 3);
        expect(parse(v1.getMemoryBlock(), e) && e.entries.size() == 1 && ! e.entries[0].hasMeta
               && e.entries[0].data == bytes("old"), "the first format can still be read");
    }

    // 曲のフォルダへの保存: 使わなくなった分だけを消し、取り出せなかった分は前の内容を残す
    void testArchiveFolder()
    {
        beginTest("edit data folder: unused files go away, failed ones stay");
        namespace F = AraArchiveFile;
        const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile("UtawaveAraFolder", "", false);
        const auto bytes = [](const juce::String& id, int size)
        {
            juce::MemoryBlock data((size_t) size, true);
            return F::combine({ F::writeCore(id, "arch", { { "src:a.wav", 1 } }, { "mod:x:a.wav" }, data) });
        };
        expect(F::Folder(dir).load().empty(), "no folder yet");
        { F::Folder f(dir); expect(f.finish()); expect(! dir.exists(), "nothing to save makes no folder"); }
        { F::Folder f(dir); f.write("A plug/in", bytes("A plug/in", 10)); f.write("B", bytes("B", 20)); expect(f.has("B") && ! f.has("C")); expect(f.finish()); }
        auto read = F::Folder(dir).load();
        expectEquals((int) read.size(), 2);
        expectEquals((int) read["A plug/in"].entries.at(0).data.getSize(), 10);

        dir.getChildFile("B.araarchive.tmp").replaceWithText("half written");
        { F::Folder f(dir); f.failed("A plug/in"); f.write("C", bytes("C", 30)); expect(! f.finish(), "tells that one failed"); }
        read = F::Folder(dir).load();
        expect(read.count("A plug/in") == 1, "the failed one keeps its old data");
        expect(read.count("B") == 0, "the unused one is gone");
        expect(read.count("C") == 1);
        expectEquals(dir.findChildFiles(juce::File::findFiles, false, "*.tmp").size(), 0, "no half-written files stay");
        { F::Folder f(dir); f.write("C", bytes("C", 40)); expect(f.finish()); }
        expectEquals((int) F::Folder(dir).load()["C"].entries.at(0).data.getSize(), 40, "overwritten");
        dir.deleteRecursively();
    }

    void testRealPluginArchiveOptIn()
    {
        const auto path = juce::SystemStats::getEnvironmentVariable("UTAWAVE_ARA_PLUGIN", {});
        if (path.isEmpty() || ! AraHost::isCompiledIn()) return;
        beginTest("real ARA plug-in (opt-in): analysis reuse, archive keeps only used data, changed files");

        auto dir = tempDir.getChildFile("ara_archive_case");
        dir.deleteRecursively(); dir.createDirectory();
        auto wavA = dir.getChildFile("voxA.wav"), wavB = dir.getChildFile("voxB.wav");
        // 解析時間を実際の長さで見たいとき: UTAWAVE_ARA_TEST_SECONDS=180 (既定 6 秒)
        const double len = juce::jmax(6.0, juce::SystemStats::getEnvironmentVariable("UTAWAVE_ARA_TEST_SECONDS", "6").getDoubleValue());
        writeVoxWav(wavA, len, { 220.0, 246.94, 261.63, 293.66, 329.63, 349.23 });
        writeVoxWav(wavB, len, { 329.63, 293.66 });
        auto araDir = dir.getChildFile("ARA");

        PluginManager pm;
        juce::addDefaultFormatsToManager(pm.getFormatManager());
        juce::VST3PluginFormat vst3;
        juce::OwnedArray<juce::PluginDescription> found;
        vst3.findAllTypesForFile(found, path);
        if (found.isEmpty()) { expect(false, "plug-in found"); return; }
        pm.getKnownPluginListRW().addType(*found[0]);
        const auto pid = found[0]->createIdentifierString();

        Scene s;
        auto* t = s.tm->addTrack("Vox");
        auto addAra = [&](const juce::File& f, double at) { auto* c = t->addClip(f, at, len); c->setAra(makeAra(pid)); return c; };
        auto removeClip = [&](AudioClip* c)
        {
            auto& clips = t->getLane(0)->clips;
            for (auto it = clips.begin(); it != clips.end(); ++it)
                if (it->get() == c) { clips.erase(it); return; }
        };
        AppSettings set;
        auto waitAnalysis = [&](AraHost& h, double& msOut)
        {
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            juce::String st;
            for (int i = 0; i < 600; ++i)   // 最大 ~30 秒
            {
                h.sync(set, kSR, kBlock);
                st = h.getDebugStatus();
                if (! st.contains("notesAnalysisIncomplete=1") && h.getAnalysingFiles().empty()) break;
                juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
            }
            msOut = juce::Time::getMillisecondCounterHiRes() - t0;
            return st;
        };

        auto host = std::make_unique<AraHost>(pm, *s.tm);
        addAra(wavA, 0.0);
        auto* cB = addAra(wavB, len + 1.0);
        double msFirst = 0.0;
        auto st = waitAnalysis(*host, msFirst);
        logMessage("first analysis of 2 files: " + juce::String(msFirst, 0) + " ms\n" + st);
        expect(! st.contains("notesAnalysisIncomplete=1"), "both files analysed");

        // 1) 消して同じファイルを置き直す → 読み直さず (reads が増えず) すぐ使える
        const int readsBefore = statNum(host->getDebugStatus(), "reads");
        removeClip(cB);
        host->sync(set, kSR, kBlock);
        cB = addAra(wavB, len + 1.0);
        host->sync(set, kSR, kBlock);
        st = host->getDebugStatus();
        expect(! st.contains("notesAnalysisIncomplete=1") && host->getAnalysingFiles().empty(),
               "re-added clip of the same file is ready at once (no re-analysis)");
        expectEquals(statNum(st, "reads"), readsBefore, "the plug-in did not read the audio again");

        // 2) 保存は今あるクリップの分だけ: B を消して保存 → 見出しに A だけ
        removeClip(cB);
        host->sync(set, kSR, kBlock);
        expect(host->saveArchives(araDir), "save ok");
        auto arch = araDir.findChildFiles(juce::File::findFiles, false, "*.araarchive");
        expectEquals(arch.size(), 1, "one archive file");
        if (arch.size() == 1)
        {
            juce::StringArray srcs; int nm = 0;
            expect(readArchiveHeader(arch[0], srcs, nm), "archive is the new format");
            expect(srcs.size() == 1 && srcs[0] == "src:voxA.wav", "only the file still in the project is stored: " + srcs.joinIntoString(","));
            expectEquals(nm, 1, "one modification stored");
            logMessage("archive size with A only: " + juce::String(arch[0].getSize()) + " bytes");
        }

        // ARA のクリップが無くなれば保存ファイルは消える
        auto* cA = t->getLane(0)->clips.front().get();
        cA->setAra({});
        host->sync(set, kSR, kBlock);
        expect(host->saveArchives(araDir), "save ok (no ARA clips)");
        expect(araDir.findChildFiles(juce::File::findFiles, false, "*.araarchive").isEmpty(),
               "archive removed when no clip uses the plug-in");
        cA->setAra(makeAra(pid));
        host->sync(set, kSR, kBlock);
        expect(host->saveArchives(araDir), "save ok (A again)");

        // 3) 開き直し (新しいホスト + 保存データ) → すぐ使えるか / 読み直すか
        host.reset();
        const int readsBeforeReopen = statNum([&] { AraHost tmp(pm, *s.tm); return tmp.getDebugStatus(); }(), "reads");
        host = std::make_unique<AraHost>(pm, *s.tm);
        host->loadArchives(araDir);
        double msReopen = 0.0;
        st = waitAnalysis(*host, msReopen);
        const int readsReopen = statNum(st, "reads") - readsBeforeReopen;
        logMessage("reopen: ready after " + juce::String(msReopen, 0) + " ms, audio reads by the plug-in=" + juce::String(readsReopen)
                   + " (first analysis took " + juce::String(msFirst, 0) + " ms)\n" + st);
        expect(! st.contains("notesAnalysisIncomplete=1"), "analysis available after reopen");
        expectEquals(statNum(st, "staleSkipped"), 0, "nothing skipped when the file is unchanged");

        // 4) 開き直す前に同じ名前で中身を上書き → 古い保存データは戻さず、解析し直す
        expect(host->saveArchives(araDir), "save before overwrite");
        host.reset();
        juce::Thread::sleep(1100);   // 更新日時を確実に変える
        writeVoxWav(wavA, 5.0, { 392.0, 349.23 });
        host = std::make_unique<AraHost>(pm, *s.tm);
        host->loadArchives(araDir);
        const int readsBeforeChanged = statNum(host->getDebugStatus(), "reads");
        double msChanged = 0.0;
        st = waitAnalysis(*host, msChanged);
        logMessage("reopen after overwrite: " + juce::String(msChanged, 0) + " ms\n" + st);
        expectEquals(statNum(st, "staleSkipped"), 1, "the overwritten file's old data is not restored");
        expect(statNum(st, "reads") > readsBeforeChanged, "the plug-in reads the new audio");
        expect(st.contains("len=240000"), "the new length (5 s) is used");

        // 5) 開いている間に同じ名前で中身を上書き → 作り直して読み直す
        juce::Thread::sleep(1100);
        writeVoxWav(wavA, 4.0, { 440.0 });
        const int readsBeforeLive = statNum(host->getDebugStatus(), "reads");
        double msLive = 0.0;
        st = waitAnalysis(*host, msLive);
        logMessage("live overwrite: " + juce::String(msLive, 0) + " ms\n" + st);
        expect(st.contains("len=192000"), "the new length (4 s) is used after a live overwrite");
        expect(statNum(st, "reads") > readsBeforeLive, "the plug-in reads the new audio");
        expect(st.contains("regions=1"), "the clip is still played by the plug-in");

        // 計測: Melodyne のトラックをまとめて作る時間 (プロジェクトを開いた直後の固まり) と、
        // 何も変わらないときの同期 1 回の時間 (タイマーで 1 秒に 20 回呼ばれる)
        {
            const int kTracks = 8;
            for (int i = 0; i < kTracks; ++i)
            {
                auto* tt = s.tm->addTrack("T" + juce::String(i));
                for (int k = 0; k < 6; ++k)
                {
                    auto* cc = tt->addClip(wavB, k * 1.0, 0.9);
                    cc->setFileOffset(k * 0.5);
                    cc->setAra(makeAra(pid));
                }
            }
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            host->sync(set, kSR, kBlock);
            const auto t1 = juce::Time::getMillisecondCounterHiRes();
            double idleMax = 0.0, idleSum = 0.0;
            for (int i = 0; i < 40; ++i)
            {
                const auto a = juce::Time::getMillisecondCounterHiRes();
                host->sync(set, kSR, kBlock);
                const auto d = juce::Time::getMillisecondCounterHiRes() - a;
                idleSum += d; idleMax = juce::jmax(idleMax, d);
            }
            logMessage("TIMING create " + juce::String(kTracks) + " ARA tracks (48 clips) in one sync: "
                       + juce::String(t1 - t0, 1) + " ms; idle sync avg " + juce::String(idleSum / 40.0, 3)
                       + " ms, max " + juce::String(idleMax, 3) + " ms");
        }

        host->clear();
        host.reset();
        dir.deleteRecursively();
    }

    // 編集が消えないこと: 鳴らしていないテイク / 見つからない音声 / 別フォルダへの保存
    void testRealPluginKeepsEditsOptIn()
    {
        const auto path = juce::SystemStats::getEnvironmentVariable("UTAWAVE_ARA_PLUGIN", {});
        if (path.isEmpty() || ! AraHost::isCompiledIn()) return;
        beginTest("real ARA plug-in (opt-in): edits of hidden takes, missing files and moved files are kept");

        auto dir = tempDir.getChildFile("ara_keep_case");
        dir.deleteRecursively(); dir.createDirectory();
        auto wavA = dir.getChildFile("keepA.wav"), wavB = dir.getChildFile("keepB.wav");
        writeVoxWav(wavA, 4.0, { 220.0, 246.94 });
        writeVoxWav(wavB, 4.0, { 329.63, 293.66 });
        auto araDir = dir.getChildFile("ARA");

        PluginManager pm;
        juce::addDefaultFormatsToManager(pm.getFormatManager());
        juce::VST3PluginFormat vst3;
        juce::OwnedArray<juce::PluginDescription> found;
        vst3.findAllTypesForFile(found, path);
        if (found.isEmpty()) { expect(false, "plug-in found"); return; }
        pm.getKnownPluginListRW().addType(*found[0]);
        const auto pid = found[0]->createIdentifierString();

        Scene s;
        auto* t = s.tm->addTrack("Vox");
        auto* cA = t->addClip(wavA, 0.0, 4.0); cA->setAra(makeAra(pid));
        auto* cB = t->addClip(wavB, 5.0, 4.0); cB->setAra(makeAra(pid));
        AppSettings set;
        auto settle = [&](AraHost& h)
        {
            for (int i = 0; i < 400; ++i)
            {
                h.sync(set, kSR, kBlock);
                if (! h.getDebugStatus().contains("notesAnalysisIncomplete=1") && h.getAnalysingFiles().empty()) break;
                juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
            }
            return h.getDebugStatus();
        };
        auto stored = [&]
        {
            juce::MemoryBlock mb;
            AraArchiveFile::Contents c;
            std::set<juce::String> names;
            for (auto& f : araDir.findChildFiles(juce::File::findFiles, false, "*.araarchive"))
                if (f.loadFileAsData(mb) && AraArchiveFile::parse(mb, c))
                    for (auto& e : c.entries)
                        for (auto& id : e.modIds) names.insert(juce::String(id).fromLastOccurrenceOf(":", false, false));
            return names;
        };

        auto host = std::make_unique<AraHost>(pm, *s.tm);
        settle(*host);
        expect(host->saveArchives(araDir) && stored().size() == 2, "both files are stored");

        // 1) B が見つからない状態で開いて保存 → B の編集も残る → 戻れば編集も戻る
        host.reset();
        auto away = dir.getChildFile("away.tmp");
        expect(wavB.moveFileTo(away), "hide B");
        host = std::make_unique<AraHost>(pm, *s.tm);
        host->loadArchives(araDir);
        settle(*host);
        expect(host->saveArchives(araDir), "save while B is missing");
        expect(stored().count("keepB.wav") == 1 && stored().count("keepA.wav") == 1, "the edits of the missing file are kept");
        host.reset();
        host = std::make_unique<AraHost>(pm, *s.tm);   // もう一度開いて保存しても残る
        host->loadArchives(araDir);
        settle(*host);
        expect(host->saveArchives(araDir) && stored().count("keepB.wav") == 1, "still kept after another open and save");
        expect(away.moveFileTo(wavB), "B is back");
        const int before = statNum(host->getDebugStatus(), "archiveRestores");
        const int readsBefore = statNum(host->getDebugStatus(), "reads");
        auto st = settle(*host);
        expectEquals(statNum(st, "archiveRestores"), before + 1, "the kept edits are given back once B is found");
        logMessage("reads after B came back: " + juce::String(statNum(st, "reads") - readsBefore) + "\n" + st);
        expect(st.contains("regions=2"), "both clips are played by the plug-in");
        settle(*host);
        expectEquals(statNum(host->getDebugStatus(), "archiveRestores"), before + 1, "and only once");

        // 2) 作業中に音声が一時的に見えなくなっても、修正を捨てない
        expect(wavB.moveFileTo(away), "hide B while open");
        settle(*host);
        expect(host->getDebugStatus().contains("mods=2"), "the edits stay in memory");
        expect(away.moveFileTo(wavB), "B is back again");
        settle(*host);

        // 3) B のクリップが鳴らしていないテイクにある状態で開いて保存 → 残る
        host->saveArchives(araDir);
        host.reset();
        auto& lane0 = t->getLane(0)->clips;
        for (size_t i = 0; i < lane0.size(); ++i)
            if (lane0[i].get() == cB)
            {
                auto keep = std::move(lane0[i]);
                lane0.erase(lane0.begin() + (long) i);
                t->ensureLane(1);
                t->getLane(1)->clips.push_back(std::move(keep));
                break;
            }
        host = std::make_unique<AraHost>(pm, *s.tm);
        host->loadArchives(araDir);
        st = settle(*host);
        expect(st.contains("mods=1"), "only the played lane is in the plug-in");
        expect(host->saveArchives(araDir) && stored().count("keepB.wav") == 1, "the edits of the hidden take are kept");

        // 4) 別名で保存で音声が別のフォルダへ移る → 編集データは移した先へ引き継ぐ
        auto dir2 = dir.getChildFile("Moved"); dir2.createDirectory();
        const int restores = statNum(host->getDebugStatus(), "archiveRestores");
        const int staleBefore = statNum(host->getDebugStatus(), "staleSkipped");   // 通算の回数
        host->prepareForFileMove();
        for (auto* c : { cA, cB })
        {
            auto dest = dir2.getChildFile(c->getFile().getFileName());
            c->getFile().copyFileTo(dest);
            c->setFile(dest);
        }
        auto araDir2 = dir2.getChildFile("ARA");
        expect(host->saveArchives(araDir2), "save right after the move");
        araDir = araDir2;
        expect(stored().size() == 2, "both files' edits are in the new folder");
        st = settle(*host);
        expectEquals(statNum(st, "archiveRestores"), restores + 1, "the edits are given back to the moved file");
        expectEquals(statNum(st, "staleSkipped"), staleBefore, "the copied file is recognised as the same audio");
        expect(t->getClipRenderer() != nullptr, "the clip is played by the plug-in again");
        expect(host->saveArchives(araDir2) && stored().size() == 2, "and nothing is lost on the next save");

        host->clear();
        host.reset();
        dir.deleteRecursively();
    }

    void testRealPluginOptIn()
    {
        const auto path = juce::SystemStats::getEnvironmentVariable("UTAWAVE_ARA_PLUGIN", {});
        if (path.isEmpty() || ! AraHost::isCompiledIn()) return;
        beginTest("real ARA plug-in (opt-in): reads audio, analyses, renders");

        // 歌に近い音 (倍音を持つ音を 3 音)
        auto wav = tempDir.getChildFile("real_vox.wav");
        {
            const int n = (int) (kSR * 4.0);
            juce::AudioBuffer<float> b(1, n);
            const double notes[] = { 220.0, 246.94, 261.63 };
            double ph = 0.0;
            for (int i = 0; i < n; ++i)
            {
                const double f = notes[juce::jmin(2, i / (n / 3))];
                ph += juce::MathConstants<double>::twoPi * f / kSR;
                double v = 0.0;
                for (int h = 1; h <= 6; ++h) v += std::sin(ph * h) / h;
                const double env = std::min(1.0, std::min(i, n - i) / (kSR * 0.02));
                b.setSample(0, i, (float) (0.25 * v * env));
            }
            juce::WavAudioFormat waf;
            using SF = juce::AudioFormatWriterOptions::SampleFormat;
            auto wopts = juce::AudioFormatWriterOptions{}.withSampleRate(kSR).withNumChannels(1)
                             .withBitsPerSample(32).withSampleFormat(SF::floatingPoint);
            wav.deleteFile();
            std::unique_ptr<juce::OutputStream> os = std::make_unique<juce::FileOutputStream>(wav);
            std::unique_ptr<juce::AudioFormatWriter> w(waf.createWriterFor(os, wopts));
            expect(w != nullptr && w->writeFromAudioSampleBuffer(b, 0, n), "write vocal-like wav");
        }

        PluginManager pm;
        juce::addDefaultFormatsToManager(pm.getFormatManager());
        juce::VST3PluginFormat vst3;
        juce::OwnedArray<juce::PluginDescription> found;
        vst3.findAllTypesForFile(found, path);
        expect(! found.isEmpty() && found[0]->hasARAExtension, "plug-in found and reports ARA");
        if (found.isEmpty()) return;
        pm.getKnownPluginListRW().addType(*found[0]);
        const auto pid = found[0]->createIdentifierString();

        Scene s;
        auto* t = s.tm->addTrack("Vox");
        auto* c = t->addClip(wav, 0.5, 4.0);
        c->setFadeInSecs(0.0); c->setFadeOutSecs(0.0);
        t->setVolume(0.0f);
        c->setAra(makeAra(pid));

        AraHost host(pm, *s.tm);
        juce::String err;
        host.onError = [&](const juce::String& m) { err = m; };
        AppSettings set;
        expect(host.sync(set, kSR, kBlock), "renderer attached");
        expect(err.isEmpty(), "no error: " + err);
        expect(t->getClipRenderer() != nullptr, "track has the ARA renderer");

        // 解析待ち (message thread で同期を回す)
        juce::String status;
        bool sawAnalysing = false;
        float maxProgress = -1.0f;
        for (int i = 0; i < 300; ++i)   // 最大 ~15 秒
        {
            juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
            host.sync(set, kSR, kBlock);
            for (auto& [f, p] : host.getAnalysingFiles()) { sawAnalysing = true; maxProgress = juce::jmax(maxProgress, p); }
            status = host.getDebugStatus();
            if (status.contains("notesAnalysisIncomplete=0") && ! status.contains("reads=0 ")) break;
        }
        logMessage("ARA status:\n" + status);
        expect(! status.contains("reads=0 "), "plug-in read audio samples");
        expect(status.contains("readFail=0"), "no read failures");
        expect(status.contains("notesAnalysisIncomplete=0"), "analysis finished");
        logMessage("analysing seen=" + juce::String(sawAnalysing ? 1 : 0) + " max progress=" + juce::String(maxProgress, 2));
        expect(host.getAnalysingFiles().empty(), "nothing is listed as analysing once analysis finished");

        // 再生でプラグインの音が出るか
        s.start();
        s.engine.play();
        auto out = captureL(s.engine, (int) (kSR * 3.0 / kBlock));
        const float before = maxAbs(out, 0, (size_t) (kSR * 0.4));
        const float during = maxAbs(out, (size_t) (kSR * 0.8), out.size());
        logMessage("peak before clip=" + juce::String(before) + " during clip=" + juce::String(during));
        expect(during > 0.01f, "plug-in renders the clip while playing");

        // 別のトラックへ移した/コピーしたクリップは、元のトラックの修正内容を引き継ぐ
        {
            auto* t2 = s.tm->addTrack("Vox copy");
            auto* cc = t2->addClip(wav, 0.5, 4.0);
            cc->setAra(makeAra(pid));
            host.sync(set, kSR, kBlock);
            const auto st = host.getDebugStatus();
            logMessage("clone status: " + st.upToFirstOccurrenceOf("\n", false, false));
            expect(st.contains("clonesStored=1") && st.contains("clonesRestored=1") && st.contains("cloneFail=0"),
                   "the other track's modification is cloned into the new track's modification");
            expect(t2->getClipRenderer() != nullptr, "the copy track gets its own renderer");
            cc->setAra({});
            host.sync(set, kSR, kBlock);
        }

        // 計測: 再生中に region を足す (分割/貼り付け相当) と、プラグインを止めて準備し直す時間
        {
            auto* c2 = t->addClip(wav, 5.0, 1.0);
            c2->setAra(makeAra(pid));
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            host.sync(set, kSR, kBlock);
            const auto t1 = juce::Time::getMillisecondCounterHiRes();
            logMessage("TIMING add region while playing: " + juce::String(t1 - t0, 2) + " ms");
            c2->setAra({});   // ARA を外す = region を外す (削除と同じ経路)
            const auto t2 = juce::Time::getMillisecondCounterHiRes();
            host.sync(set, kSR, kBlock);
            const auto t3 = juce::Time::getMillisecondCounterHiRes();
            logMessage("TIMING remove region while playing: " + juce::String(t3 - t2, 2) + " ms");

            // 音のへこみ: クリップの途中 (2.0s) から 0.4s 流し、途中で region の追加/削除を挟む。
            // ブロックごとの RMS を並べて落ち込みを見る
            auto rmsRun = [&](bool withChange)
            {
                s.engine.setPosition(2.0);
                juce::String line;
                for (int b = 0; b < 40; ++b)
                {
                    if (withChange && b == 10)
                    {
                        auto* c3 = t->addClip(wav, 6.0, 1.0);
                        c3->setAra(makeAra(pid));
                        host.sync(set, kSR, kBlock);
                    }
                    auto blk = captureL(s.engine, 1);
                    double sum = 0.0;
                    for (auto v : blk) sum += (double) v * v;
                    line << juce::String(std::sqrt(sum / (double) blk.size()), 3) << " ";
                }
                return line;
            };
            logMessage("RMS no change : " + rmsRun(false));
            logMessage("RMS add@b10   : " + rmsRun(true));
        }

        // 停止中も再生役を回す (位置を伝える)。停止直後の数 ms はプラグインのフェードアウトで、
        // それ以降はクリップの音が鳴らない
        s.engine.stop();
        s.engine.setPosition(1.5);
        auto stopped = captureL(s.engine, (int) (kSR * 0.5 / kBlock));
        const float afterFade = maxAbs(stopped, (size_t) kBlock, stopped.size());
        logMessage("peak while stopped (after the first block)=" + juce::String(afterFade));
        expect(afterFade < 1.0e-4f, "plug-in is silent while stopped");

        // 書き出し: 非リアルタイムで修正後 (ここでは無修正) の音が書かれる
        expect(! host.isAnalysisPending(), "analysis is not pending");
        for (const bool pre : { false, true })
        {
            juce::AudioBuffer<float> ex;
            s.engine.renderOfflineRange(0.0, 4.5, ex, {}, {}, pre);
            float exBefore = 0.0f, exDuring = 0.0f;
            for (int i = 0; i < ex.getNumSamples(); ++i)
            {
                const float v = std::abs(ex.getSample(0, i));
                if (i < (int) (kSR * 0.4)) exBefore = juce::jmax(exBefore, v);
                else if (i > (int) (kSR * 0.8)) exDuring = juce::jmax(exDuring, v);
            }
            logMessage(juce::String(pre ? "pre" : "post") + " export peak before=" + juce::String(exBefore)
                       + " during=" + juce::String(exDuring));
            expect(exDuring > 0.1f && exBefore < 1.0e-3f, "export contains the plug-in's sound at the clip");
        }

        // レンダー: クリップの範囲ちょうどの WAV
        {
            juce::String rerr;
            const auto rf = tempDir.getChildFile("real_vox_ara.wav");
            expect(host.renderClipToFile(t, c, rf, kSR, kBlock, rerr), "render ok: " + rerr);
            juce::AudioFormatManager fm; fm.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> rr(fm.createReaderFor(rf));
            expect(rr != nullptr, "rendered file is readable");
            if (rr != nullptr)
            {
                expect(rr->numChannels == 1, "mono source -> mono file");
                expect(std::abs(rr->lengthInSamples - (juce::int64) (4.0 * kSR)) <= 1, "length = clip duration");
                juce::AudioBuffer<float> rb((int) rr->numChannels, (int) rr->lengthInSamples);
                rr->read(&rb, 0, rb.getNumSamples(), 0, true, true);
                const float peak = rb.getMagnitude(0, rb.getNumSamples());
                logMessage("rendered peak=" + juce::String(peak));
                expect(peak > 0.1f, "rendered file has the plug-in's sound");
                // 書き出し (同じ位置) とサンプル単位で揃っている = 位置ずれなし
                juce::AudioBuffer<float> ex;
                s.engine.renderOfflineRange(0.5, 4.5, ex, {}, {}, true);
                float maxDiff = 0.0f;
                const int cmpN = juce::jmin(rb.getNumSamples(), ex.getNumSamples());
                for (int i = 0; i < cmpN; ++i)
                    maxDiff = juce::jmax(maxDiff, std::abs(rb.getSample(0, i) - ex.getSample(0, i)));
                logMessage("render vs export maxDiff=" + juce::String(maxDiff));
                expect(maxDiff < 1.0e-3f, "rendered file lines up with the export");
            }
            // 再生中のインスタンスは無事 (レンダーは使い捨てインスタンス)
            s.engine.play();
            s.engine.setPosition(1.5);
            auto again = captureL(s.engine, (int) (kSR * 0.5 / kBlock));
            expect(maxAbs(again, (size_t) kBlock * 2, again.size()) > 0.01f, "playback still works after render");
            s.engine.stop();
        }
        host.clear();
    }
};

static AraTests araTests;
