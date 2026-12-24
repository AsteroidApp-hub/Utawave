// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — AudioEngine 実時間パス (audioDeviceIOCallbackWithContext) のユニットテスト
//
// オーディオデバイスの代わりにスタブ (FakeAudioIODevice) で audioDeviceAboutToStart を
// 通し、デバイスコールバックをテストスレッドから直接駆動する。これにより従来
// renderOfflineRange 経由でしか検証できなかった「再生ブランチ」(スナップショット grab /
// renderClip / Mute・Solo / 停止時無音 / clearPlayback バリア / 遅延破棄 + 再構築) を
// デバイス無し・決定論的に検証する。
//
// 定石:
// - コールバックは単一スレッド (テストスレッド) から逐次呼ぶ。audio thread と UI thread の
//   並行性そのものは対象外 (lock-free 構造のレースは実機 QA / TSan の領分)
// - 内容検証は ExportEngineTests と同じく const 値 WAV + fade 0 + vol 0dB / pan 0 で行う
//   (pan はリニアバランス則・center 減衰なし、mono は L/R 複製)

#include <JuceHeader.h>
#include <cmath>

#include "../Source/Audio/ZeroCrossing.h"
#include "../Source/Audio/AudioEngine.h"
#include "../Source/Tracks/TrackManager.h"
#include "../Source/Tracks/Track.h"
#include "../Source/Tracks/AudioClip.h"
#include "../Source/VST/PluginChain.h"
#include "../Source/Audio/builtin/BuiltInFactory.h"
#include "../Source/Recording/RecordingManager.h"
#include "../Source/Edit/ClipMixdown.h"

namespace
{
constexpr double kSR    = 48000.0;
constexpr int    kBlock = 512;

// 一定ゲインを掛けるだけの最小スタブプラグイン (モニタ FX 経路の検証用)。
// 信号がチェーンを通ったか (= ゲインが乗ったか) を出力ピークで判定できる。
class GainFakePlugin : public juce::AudioPluginInstance
{
public:
    explicit GainFakePlugin(float g)
        : juce::AudioPluginInstance(BusesProperties()
              .withInput ("In",  juce::AudioChannelSet::stereo())
              .withOutput("Out", juce::AudioChannelSet::stereo())),
          gain(g) {}
    float gain { 1.0f };
    const juce::String getName() const override            { return "Gain"; }
    void prepareToPlay(double, int) override               {}
    void releaseResources() override                       {}
    void processBlock(juce::AudioBuffer<float>& b, juce::MidiBuffer&) override { b.applyGain(gain); }
    using juce::AudioProcessor::processBlock;
    double getTailLengthSeconds() const override           { return 0.0; }
    bool acceptsMidi() const override                      { return false; }
    bool producesMidi() const override                     { return false; }
    juce::AudioProcessorEditor* createEditor() override    { return nullptr; }
    bool hasEditor() const override                        { return false; }
    int getNumPrograms() override                          { return 1; }
    int getCurrentProgram() override                       { return 0; }
    void setCurrentProgram(int) override                   {}
    const juce::String getProgramName(int) override        { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override  {}
    void setStateInformation(const void*, int) override    {}
    void fillInPluginDescription(juce::PluginDescription& d) const override { d.name = getName(); }
};

// prepareToPlay されたときだけゲインを掛けるスタブ (未 prepare では素通り)。
// 「モニター返しのチェーンが確実に prepare される」保証を検証するため。
class PrepareGatedFakePlugin : public juce::AudioPluginInstance
{
public:
    explicit PrepareGatedFakePlugin(float g)
        : juce::AudioPluginInstance(BusesProperties()
              .withInput ("In",  juce::AudioChannelSet::stereo())
              .withOutput("Out", juce::AudioChannelSet::stereo())),
          gain(g) {}
    float gain { 1.0f };
    bool  prepared { false };
    const juce::String getName() const override            { return "PrepGate"; }
    void prepareToPlay(double, int) override               { prepared = true; }
    void releaseResources() override                       { prepared = false; }
    void processBlock(juce::AudioBuffer<float>& b, juce::MidiBuffer&) override
        { if (prepared) b.applyGain(gain); }   // 未 prepare なら何もしない
    using juce::AudioProcessor::processBlock;
    double getTailLengthSeconds() const override           { return 0.0; }
    bool acceptsMidi() const override                      { return false; }
    bool producesMidi() const override                     { return false; }
    juce::AudioProcessorEditor* createEditor() override    { return nullptr; }
    bool hasEditor() const override                        { return false; }
    int getNumPrograms() override                          { return 1; }
    int getCurrentProgram() override                       { return 0; }
    void setCurrentProgram(int) override                   {}
    const juce::String getProgramName(int) override        { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override  {}
    void setStateInformation(const void*, int) override    {}
    void fillInPluginDescription(juce::PluginDescription& d) const override { d.name = getName(); }
};

// prepareToPlay の呼び出し回数を数えるスタブ。「preparePlayback の再構築が prepare 済みチェーンを
// 再 prepare しない」(再生中編集で全プラグインがフル再初期化され音が止まる問題の修正) の検証用。
class PrepareCountFakePlugin : public juce::AudioPluginInstance
{
public:
    PrepareCountFakePlugin()
        : juce::AudioPluginInstance(BusesProperties()
              .withInput ("In",  juce::AudioChannelSet::stereo())
              .withOutput("Out", juce::AudioChannelSet::stereo())) {}
    int prepareCount { 0 };
    const juce::String getName() const override            { return "PrepCount"; }
    void prepareToPlay(double, int) override               { ++prepareCount; }
    void releaseResources() override                       {}
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override {}
    using juce::AudioProcessor::processBlock;
    double getTailLengthSeconds() const override           { return 0.0; }
    bool acceptsMidi() const override                      { return false; }
    bool producesMidi() const override                     { return false; }
    juce::AudioProcessorEditor* createEditor() override    { return nullptr; }
    bool hasEditor() const override                        { return false; }
    int getNumPrograms() override                          { return 1; }
    int getCurrentProgram() override                       { return 0; }
    void setCurrentProgram(int) override                   {}
    const juce::String getProgramName(int) override        { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override  {}
    void setStateInformation(const void*, int) override    {}
    void fillInPluginDescription(juce::PluginDescription& d) const override { d.name = getName(); }
};

// 入力に関係なく buffer を定数で埋める最小スタブ (Melodyne が「停止中に自前でプレビュー音を
// 生成する」挙動を模す)。停止中プラグインプレビューの検証用。
class GeneratorFakePlugin : public juce::AudioPluginInstance
{
public:
    explicit GeneratorFakePlugin(float v)
        : juce::AudioPluginInstance(BusesProperties()
              .withInput ("In",  juce::AudioChannelSet::stereo())
              .withOutput("Out", juce::AudioChannelSet::stereo())),
          value(v) {}
    float value { 0.0f };
    const juce::String getName() const override            { return "Gen"; }
    void prepareToPlay(double, int) override               {}
    void releaseResources() override                       {}
    void processBlock(juce::AudioBuffer<float>& b, juce::MidiBuffer&) override
    {
        for (int ch = 0; ch < b.getNumChannels(); ++ch)
            juce::FloatVectorOperations::fill(b.getWritePointer(ch), value, b.getNumSamples());
    }
    using juce::AudioProcessor::processBlock;
    double getTailLengthSeconds() const override           { return 0.0; }
    bool acceptsMidi() const override                      { return false; }
    bool producesMidi() const override                     { return false; }
    juce::AudioProcessorEditor* createEditor() override    { return nullptr; }
    bool hasEditor() const override                        { return false; }
    int getNumPrograms() override                          { return 1; }
    int getCurrentProgram() override                       { return 0; }
    void setCurrentProgram(int) override                   {}
    const juce::String getProgramName(int) override        { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override  {}
    void setStateInformation(const void*, int) override    {}
    void fillInPluginDescription(juce::PluginDescription& d) const override { d.name = getName(); }
};

// L サンプルの純遅延 + getLatencySamples()==L を報告するスタブ (PDC 遅延ラインの行使用)。
// これを挿したトラックが「最遅」になり、プラグイン無しの他トラックに遅延ラインが付く。
class LatencyFakePlugin : public juce::AudioPluginInstance
{
public:
    explicit LatencyFakePlugin(int latencySamples)
        : juce::AudioPluginInstance(BusesProperties()
              .withInput ("In",  juce::AudioChannelSet::stereo())
              .withOutput("Out", juce::AudioChannelSet::stereo())),
          lat(latencySamples)
    { setLatencySamples(lat); }
    const juce::String getName() const override            { return "Latency"; }
    void prepareToPlay(double, int) override
    {
        dl.setSize(2, juce::jmax(1, lat), false, true, true);
        dl.clear();
        pos = 0;
        setLatencySamples(lat);
    }
    void releaseResources() override                       {}
    void processBlock(juce::AudioBuffer<float>& b, juce::MidiBuffer&) override
    {
        if (lat <= 0) return;
        const int nCh = juce::jmin(2, b.getNumChannels());
        for (int i = 0; i < b.getNumSamples(); ++i)
        {
            for (int ch = 0; ch < nCh; ++ch)
            {
                const float delayed = dl.getSample(ch, pos);
                dl.setSample(ch, pos, b.getSample(ch, i));
                b.setSample(ch, i, delayed);
            }
            pos = (pos + 1) % lat;
        }
    }
    using juce::AudioProcessor::processBlock;
    double getTailLengthSeconds() const override           { return 0.0; }
    bool acceptsMidi() const override                      { return false; }
    bool producesMidi() const override                     { return false; }
    juce::AudioProcessorEditor* createEditor() override    { return nullptr; }
    bool hasEditor() const override                        { return false; }
    int getNumPrograms() override                          { return 1; }
    int getCurrentProgram() override                       { return 0; }
    void setCurrentProgram(int) override                   {}
    const juce::String getProgramName(int) override        { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override  {}
    void setStateInformation(const void*, int) override    {}
    void fillInPluginDescription(juce::PluginDescription& d) const override { d.name = getName(); }
private:
    int lat { 0 };
    juce::AudioBuffer<float> dl;
    int pos { 0 };
};

// ノートが押されている間だけ 0.5 を出力する MIDI 反応スタブ (VSTi 音源の代役)。
// 「ライブ MIDI が INS チェーンへ届いたか」を出力レベルで判定できる
class MidiTriggeredFakePlugin : public juce::AudioPluginInstance
{
public:
    MidiTriggeredFakePlugin()
        : juce::AudioPluginInstance(BusesProperties()
              .withInput ("In",  juce::AudioChannelSet::stereo())
              .withOutput("Out", juce::AudioChannelSet::stereo())) {}
    int heldNotes { 0 };
    const juce::String getName() const override            { return "MidiTriggered"; }
    void prepareToPlay(double, int) override               {}
    void releaseResources() override                       {}
    void processBlock(juce::AudioBuffer<float>& b, juce::MidiBuffer& midi) override
    {
        for (const auto meta : midi)
        {
            const auto m = meta.getMessage();
            if      (m.isNoteOn())      ++heldNotes;
            else if (m.isNoteOff())     heldNotes = juce::jmax(0, heldNotes - 1);
            else if (m.isAllNotesOff()) heldNotes = 0;
        }
        if (heldNotes > 0)
            for (int ch = 0; ch < b.getNumChannels(); ++ch)
                juce::FloatVectorOperations::fill(b.getWritePointer(ch), 0.5f, b.getNumSamples());
    }
    using juce::AudioProcessor::processBlock;
    double getTailLengthSeconds() const override           { return 0.0; }
    bool acceptsMidi() const override                      { return true; }
    bool producesMidi() const override                     { return false; }
    juce::AudioProcessorEditor* createEditor() override    { return nullptr; }
    bool hasEditor() const override                        { return false; }
    int getNumPrograms() override                          { return 1; }
    int getCurrentProgram() override                       { return 0; }
    void setCurrentProgram(int) override                   {}
    const juce::String getProgramName(int) override        { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override  {}
    void setStateInformation(const void*, int) override    {}
    void fillInPluginDescription(juce::PluginDescription& d) const override { d.name = getName(); }
};

// audioDeviceAboutToStart に渡す最小スタブ。SR / buffer size / チャンネル構成だけを返す。
struct FakeAudioIODevice : public juce::AudioIODevice
{
    FakeAudioIODevice() : juce::AudioIODevice("FakeDevice", "FakeType") {}

    juce::StringArray getOutputChannelNames() override        { return { "L", "R" }; }
    juce::StringArray getInputChannelNames() override         { return { "In 1", "In 2" }; }
    juce::Array<double> getAvailableSampleRates() override    { return { kSR }; }
    juce::Array<int> getAvailableBufferSizes() override       { return { kBlock }; }
    int getDefaultBufferSize() override                       { return kBlock; }
    juce::String open(const juce::BigInteger&, const juce::BigInteger&,
                      double, int) override                   { return {}; }
    void close() override                                     {}
    bool isOpen() override                                    { return true; }
    void start(juce::AudioIODeviceCallback*) override         {}
    void stop() override                                      {}
    bool isPlaying() override                                 { return false; }
    juce::String getLastError() override                      { return {}; }
    int getCurrentBufferSizeSamples() override                { return blockSize; }
    double getCurrentSampleRate() override                    { return kSR; }
    int getCurrentBitDepth() override                         { return 32; }
    juce::BigInteger getActiveOutputChannels() const override { juce::BigInteger b; b.setRange(0, 2, true); return b; }
    juce::BigInteger getActiveInputChannels() const override  { juce::BigInteger b; b.setRange(0, 2, true); return b; }
    int getOutputLatencyInSamples() override                  { return outLatency; }
    int getInputLatencyInSamples() override                   { return inLatency; }

    // 録音レイテンシ補正テスト用 (既定 0 = 他テストへの影響なし)
    int inLatency  { 0 };
    int outLatency { 0 };
    // デバイス再起動 (バッファサイズ変更) テスト用 (既定 kBlock = 他テストへ影響なし)
    int blockSize  { kBlock };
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
    if (!fos->openedOk()) return false;
    std::unique_ptr<juce::OutputStream> os = std::move(fos);
    std::unique_ptr<juce::AudioFormatWriter> w(waf.createWriterFor(os, wopts));
    return w != nullptr && w->writeFromAudioSampleBuffer(b, 0, numSamples);
}

// 変化する (正弦波) モノ WAV。const だとストリーミングが壊れていても一致してしまうため、
// ディスクストリーミングの決定論テストには「位置で値が変わる」ソースを使う。
bool writeMonoSineWav(const juce::File& f, int numSamples, double freq)
{
    juce::AudioBuffer<float> b(1, numSamples);
    for (int i = 0; i < numSamples; ++i)
        b.setSample(0, i, 0.5f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * freq * i / kSR));
    juce::WavAudioFormat waf;
    using SF = juce::AudioFormatWriterOptions::SampleFormat;
    auto wopts = juce::AudioFormatWriterOptions{}
                     .withSampleRate(kSR).withNumChannels(1)
                     .withBitsPerSample(32).withSampleFormat(SF::floatingPoint);
    f.getParentDirectory().createDirectory();
    f.deleteFile();
    auto fos = std::make_unique<juce::FileOutputStream>(f);
    if (!fos->openedOk()) return false;
    std::unique_ptr<juce::OutputStream> os = std::move(fos);
    std::unique_ptr<juce::AudioFormatWriter> w(waf.createWriterFor(os, wopts));
    return w != nullptr && w->writeFromAudioSampleBuffer(b, 0, numSamples);
}

// numBlocks 分コールバックを駆動し、全出力サンプル (2ch) をまとめたバッファを返す。
// sleepEvery>0 なら sleepEvery ブロックごとに少し眠り、先読みスレッドにリングを満たす隙を与える
// (ストリーミング ON 経路でリングヒットを実際に行使するため。出力比較自体は値のみで時刻非依存)。
juce::AudioBuffer<float> captureOutput(AudioEngine& engine, int numBlocks, int sleepEvery = 0)
{
    juce::AudioBuffer<float> all(2, numBlocks * kBlock);
    all.clear();
    juce::AudioBuffer<float> out(2, kBlock);
    for (int b = 0; b < numBlocks; ++b)
    {
        out.clear();
        float* chans[2] = { out.getWritePointer(0), out.getWritePointer(1) };
        engine.audioDeviceIOCallbackWithContext(nullptr, 0, chans, 2, kBlock, {});
        all.copyFrom(0, b * kBlock, out, 0, 0, kBlock);
        all.copyFrom(1, b * kBlock, out, 1, 0, kBlock);
        if (sleepEvery > 0 && (b % sleepEvery) == 0) juce::Thread::sleep(3);
    }
    return all;
}

// numBlocks 分、const 値のモノ入力つきでコールバックを駆動する (録音ゲートテスト用)
void runBlocksWithInput(AudioEngine& engine, int numBlocks, float inputValue)
{
    juce::AudioBuffer<float> out(2, kBlock), in(1, kBlock);
    juce::FloatVectorOperations::fill(in.getWritePointer(0), inputValue, kBlock);
    const float* ins[1] = { in.getReadPointer(0) };
    for (int i = 0; i < numBlocks; ++i)
    {
        out.clear();
        float* chans[2] = { out.getWritePointer(0), out.getWritePointer(1) };
        engine.audioDeviceIOCallbackWithContext(ins, 1, chans, 2, kBlock, {});
    }
}

// numBlocks 分コールバックを駆動し、全ブロックの L/R 絶対値ピークを返す
juce::Range<float> runBlocks(AudioEngine& engine, int numBlocks,
                             float* outPeakL = nullptr, float* outPeakR = nullptr)
{
    juce::AudioBuffer<float> out(2, kBlock);
    float peakL = 0.0f, peakR = 0.0f;
    for (int i = 0; i < numBlocks; ++i)
    {
        out.clear();
        float* chans[2] = { out.getWritePointer(0), out.getWritePointer(1) };
        engine.audioDeviceIOCallbackWithContext(nullptr, 0, chans, 2, kBlock, {});
        peakL = juce::jmax(peakL, out.getMagnitude(0, 0, kBlock));
        peakR = juce::jmax(peakR, out.getMagnitude(1, 0, kBlock));
    }
    if (outPeakL) *outPeakL = peakL;
    if (outPeakR) *outPeakR = peakR;
    return { juce::jmin(peakL, peakR), juce::jmax(peakL, peakR) };
}
} // namespace

struct AudioEngineRealtimeTests : public juce::UnitTest
{
    AudioEngineRealtimeTests() : juce::UnitTest("AudioEngine realtime callback") {}

    juce::File tempDir;

    void runTest() override
    {
        tempDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                      .getChildFile("UtawaveAudioEngineTests");
        tempDir.deleteRecursively();
        tempDir.createDirectory();

        testPlaybackRendersClip();
        testNotPlayingIsSilent();
        testMuteAndSolo();
        testTakeLaneSoloWhilePlaying();
        testLiveMidiTargetAfterReorder();
        testClickPlaybackMatchesExport();
        testClickTiming();
        testStoppedPreviewMatchesPlaybackLevel();
        testSoloSilencesClick();
        testMultiTrackClipIndexRouting();
        testClearPlaybackBarrier();
        testDeferredDestructionRebuild();
        testShutdownReleasesPendingGraveyard();
        testRebuildSkipsPreparedChains();
        testRecordingLatencyComp();
        testRecordingFollowsWhatTheSingerHears();
        testRecordingWriteGate();
        testRecordingFirstWriteMarker();
        testRetroFirstWriteMarker();
        testLoopTakesWithLateFile();
        testTracksRecordedTogetherStartTogether();
        testStereoWriterMonoInput();
        testLoopWrapFromOutside();
        testLoopIsSampleExact();
        testMidiNotesDoNotHang();
        testClipsCoveredWhilePlaying();
        testGainEnvelopeEditedWhilePlaying();
        testMonitorThroughInserts();
        testStoppedPluginPreview();
        testLiveMidiInput();
        testShortBlocksWhileStopped();
        testMidiStateResetOnRestart();
        testAppCaptureMix();
        testDiskStreamingDeterminism();
        testMulticoreDeterminism();
        testMulticoreExportDeterminism();
        testEmptyRangeOfflineRender();
        testZeroCrossingFades();
        testFolderBus();
        testBufferSizeChangeWhilePlaying();
        testOverlappingClips();

        tempDir.deleteRecursively();
    }

    // シーン構築 + デバイス開始の共通部
    struct Scene
    {
        juce::AudioFormatManager fmt;
        std::unique_ptr<TrackManager> tm;
        FakeAudioIODevice device;
        AudioEngine engine;
        Scene()
        {
            fmt.registerBasicFormats();
            tm = std::make_unique<TrackManager>(fmt);
        }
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

    // 同じレーンでクリップが重なった時の再生 (後ろに並ぶクリップが前面)
    void testOverlappingClips()
    {
        auto one = tempDir.getChildFile("ov1.wav");
        auto two = tempDir.getChildFile("ov2.wav");
        expect(writeMonoConstWav(one, (int) (kSR * 12.0), 0.5f)
               && writeMonoConstWav(two, (int) (kSR * 12.0), 0.1f), "source write");

        struct Mix
        {
            Scene s;
            Track* t { nullptr };
            Mix() { t = s.tm->addTrack({}, false); t->setVolume(0.0f); t->setPan(0.0f); }
            AudioClip* add(const juce::File& f, double start, double dur, double offset, double fade = 0.0)
            {
                auto* c = t->addClipToLane0(f, start, dur);
                c->setFileOffset(offset); c->setFadeInSecs(fade); c->setFadeOutSecs(fade);
                return c;
            }
            // [a, b] の最小/最大
            juce::Range<float> range(double a, double b)
            {
                s.start();
                juce::AudioBuffer<float> out;
                s.engine.renderOfflineRange(a, b, out);
                return out.findMinMax(0, 0, out.getNumSamples());
            }
        };

        beginTest("overlap: crossfade between two pieces of the same audio keeps the level");
        {
            Mix m;
            m.add(one, 0.0, 1.030, 0.0)->setFadeOutSecs(0.030);
            m.add(one, 1.0, 1.0,   1.0)->setFadeInSecs(0.030);
            const auto r = m.range(0.5, 1.5);
            expectWithinAbsoluteError(r.getStart(), 0.5f, 0.002f, "no dip at the joint");
            expectWithinAbsoluteError(r.getEnd(),   0.5f, 0.002f, "no bump at the joint");
        }

        beginTest("overlap: two clips on top of a long clip each replace it");
        {
            Mix m;
            m.add(one, 0.0, 10.0, 0.0);
            m.add(two, 2.0, 1.0, 0.0);
            m.add(two, 5.0, 1.0, 0.0);
            expectWithinAbsoluteError(m.range(2.1, 2.9).getEnd(), 0.1f, 0.002f, "first cover");
            expectWithinAbsoluteError(m.range(3.1, 4.9).getEnd(), 0.5f, 0.002f, "between");
            expectWithinAbsoluteError(m.range(5.1, 5.9).getEnd(), 0.1f, 0.002f, "second cover (no doubling)");
            expectWithinAbsoluteError(m.range(6.1, 9.9).getEnd(), 0.5f, 0.002f, "after");
        }

        beginTest("overlap: volume curve and long fades stay in place when the clip is covered");
        {
            Mix m;
            auto* c = m.add(one, 0.0, 10.0, 0.0);
            c->setFadeInSecs(3.0);
            c->setFadeOutSecs(3.0);
            c->getGainPointsRW() = { { 0.0, 0.0f }, { 6.0, 0.0f }, { 6.001, -20.0f }, { 10.0, -20.0f } };
            m.add(two, 4.0, 1.0, 0.0);
            expectWithinAbsoluteError(m.range(3.5, 3.9).getStart(), 0.5f, 0.002f, "no early fade-out");
            expectWithinAbsoluteError(m.range(5.1, 5.9).getStart(), 0.5f, 0.002f, "no second fade-in, curve in place");
            expectWithinAbsoluteError(m.range(6.1, 6.9).getEnd(), 0.05f, 0.002f, "curve drops at 6 s");
        }
        {
            Mix m;
            auto* c = m.add(one, 0.0, 6.0, 0.0);
            c->getGainPointsRW() = { { 0.0, 0.0f }, { 3.0, 0.0f }, { 3.001, -20.0f } };
            m.add(two, 0.0, 2.0, 0.0);   // 左側を覆う
            expectWithinAbsoluteError(m.range(2.1, 2.9).getStart(), 0.5f, 0.002f, "before the drop");
            expectWithinAbsoluteError(m.range(3.1, 4.9).getEnd(), 0.05f, 0.002f, "drop stays at 3 s");
        }

        beginTest("overlap: a fade that is partly covered still follows its own line");
        {
            Mix m;
            auto* c = m.add(one, 0.0, 10.0, 0.0);
            c->setFadeInSecs(4.0);
            c->setFadeOutSecs(4.0);
            m.add(two, 1.0, 1.0, 0.0);   // フェードインの途中 (1〜2 秒) を覆う
            m.add(two, 8.0, 3.0, 0.0);   // フェードアウトの途中 (8 秒から) を覆う
            expectWithinAbsoluteError(m.range(0.5, 0.501).getEnd(), 0.0625f, 0.002f, "fading in");
            expectWithinAbsoluteError(m.range(3.0, 3.001).getEnd(), 0.375f, 0.002f, "the fade-in goes on after the cover");
            expectWithinAbsoluteError(m.range(5.0, 5.9).getStart(), 0.5f, 0.002f, "full level in the middle");
            expectWithinAbsoluteError(m.range(7.0, 7.001).getEnd(), 0.375f, 0.002f, "fading out before the cover");
            expectWithinAbsoluteError(m.range(8.1, 9.9).getEnd(), 0.1f, 0.002f, "covered");
        }

        beginTest("overlap: neighbours that touch within a rounding error are not cut");
        {
            for (const double tiny : { -1.0e-8, 0.0, 1.0e-8, 1.0e-6 })
            {
                Mix m;
                m.add(one, 0.0, 2.0 + tiny, 0.0)->setFadeOutSecs(1.0);
                m.add(one, 2.0, 2.0, 0.0);
                expectWithinAbsoluteError(m.range(1.5, 1.501).getEnd(), 0.25f, 0.002f, "the long fade-out is kept");
            }
        }

        beginTest("consolidate mixes overlapping clips exactly as they play");
        {
            Mix m;
            auto sine = tempDir.getChildFile("ovs.wav");
            expect(writeMonoSineWav(sine, (int) (kSR * 6.0), 330.0), "source write");
            auto* c = m.add(sine, 0.0, 5.0, 0.5, 1.0);
            c->getGainPointsRW() = { { 0.0, 0.0f }, { 5.0, -12.0f } };
            m.add(two, 2.0, 0.5, 0.0, 0.010);
            m.add(sine, 3.5, 0.5, 0.0, 0.010);
            m.add(two, 4.97, 1.0, 0.0, 0.030)->setGain(0.5f);
            m.s.start();
            juce::AudioBuffer<float> played;
            m.s.engine.renderOfflineRange(0.0, 6.0, played);

            std::vector<AudioClip*> clips;
            std::vector<std::unique_ptr<juce::AudioFormatReader>> readers;
            for (auto& cp : m.t->getLane(0)->clips)
            {
                clips.push_back(cp.get());
                readers.emplace_back(m.s.fmt.createReaderFor(cp->getFile()));
            }
            juce::AudioBuffer<float> mixed(1, (int) (kSR * 6.0));
            mixed.clear();
            ClipMixdown::mix(clips, readers, kSR, 0.0, mixed);
            float worst = 0.0f;
            for (int i = 0; i < juce::jmin(played.getNumSamples(), mixed.getNumSamples()); ++i)
                worst = juce::jmax(worst, std::abs(played.getSample(0, i) - mixed.getSample(0, i)));
            expect(worst < 0.003f, "worst difference " + juce::String(worst, 5));
        }
    }

    // 再生中のデバイス再起動 (Audio Settings のバッファサイズ変更) の回帰テスト (実クラッシュ id46)。
    // 旧実装は aboutToStart が dirty を立てるだけで、再生中は次の play() までスナップショットを
    // 再構築しなかった。旧 blockSize (512) で確保した PDC 遅延ラインへ大きい numSamples (2048) を
    // 一括コピーすると範囲外書き込み = ヒープ破壊になり、後続の malloc で落ちていた
    // (「再生しながらバッファ変更 → 音が壊れる → 戻すと落ちる」の実機再現手順と一致)。
    // 修正 = (1) aboutToStart が再生中は即 preparePlayback (message thread のとき)、
    //        (2) applyDelayLine のチャンク分割ガード (不整合期間も境界内で処理)。
    void testBufferSizeChangeWhilePlaying()
    {
        beginTest("device restart while playing: PDC delay lines survive a buffer size change");

        auto wav = tempDir.getChildFile("bufchg.wav");
        expect(writeMonoConstWav(wav, (int)(kSR * 6.0), 0.5f), "write const wav");

        Scene s;
        auto* heavy = s.addConstTrack(wav, 6.0);   // レイテンシ持ち = 最遅トラック (自身の遅延ラインは 0)
        s.addConstTrack(wav, 6.0);                 // プラグイン無し = こちらに 600 サンプルの遅延ラインが付く
        heavy->getPluginChain().addPlugin(std::make_unique<LatencyFakePlugin>(600));
        s.start();
        s.engine.play();

        // 512 ブロックで定常状態へ (PDC 整列後 0.5 + 0.5 = ~1.0)
        float pL = 0, pR = 0;
        runBlocks(s.engine, 10, &pL, &pR);
        expectWithinAbsoluteError(pL, 1.0f, 0.03f, "steady mix before device restart");

        // ── 再生したままデバイス再起動 (バッファサイズ 512 → 2048) ──
        FakeAudioIODevice bigDevice;
        bigDevice.blockSize = 2048;
        s.engine.audioDeviceAboutToStart(&bigDevice);

        // 新ブロックサイズで駆動しても壊れず、数ブロックで定常ミックスへ戻る
        juce::AudioBuffer<float> out(2, 2048);
        float peak = 0.0f;
        bool finite = true;
        for (int b = 0; b < 20; ++b)
        {
            out.clear();
            float* chans[2] = { out.getWritePointer(0), out.getWritePointer(1) };
            s.engine.audioDeviceIOCallbackWithContext(nullptr, 0, chans, 2, 2048, {});
            peak = out.getMagnitude(0, 0, 2048);
            for (int i = 0; i < 2048 && finite; ++i)
                if (!std::isfinite(out.getSample(0, i)) || std::abs(out.getSample(0, i)) > 4.0f)
                    finite = false;
        }
        expect(finite, "output stays finite/bounded after the block-size change");
        expectWithinAbsoluteError(peak, 1.0f, 0.05f, "steady mix restored at the new block size");

        // ── バッファを元へ戻す (実機の再現手順ではここで落ちていた) ──
        FakeAudioIODevice smallDevice;   // 既定 512
        s.engine.audioDeviceAboutToStart(&smallDevice);
        runBlocks(s.engine, 10, &pL, &pR);
        expectWithinAbsoluteError(pL, 1.0f, 0.05f, "steady mix restored after changing back");
    }

    void testFolderBus()
    {
        beginTest("folder track: bus routing, folder volume, mute/solo inheritance");

        auto wav = tempDir.getChildFile("folderbus.wav");
        expect(writeMonoConstWav(wav, (int)(kSR * 4.0), 0.5f), "write const wav");

        Scene s;
        auto* child   = s.addConstTrack(wav, 4.0);   // フォルダ配下にする
        auto* sibling = s.addConstTrack(wav, 4.0);   // トップレベルのまま
        auto* folder  = s.tm->addFolderTrack();
        expect(folder != nullptr && folder->isFolderTrack(), "folder track created");
        child->setFolderParent(folder);
        s.tm->normalizeFolderContiguity();           // 子=フォルダ直後の不変条件を回復
        s.start();
        s.engine.play();

        // (1) フォルダ Vol 0dB: 子 0.5 (バス経由) + 兄弟 0.5 = ~1.0 (センター素通り)
        float pL = 0, pR = 0;
        runBlocks(s.engine, 12, &pL, &pR);
        expectWithinAbsoluteError(pL, 1.0f, 0.03f, "child routes through folder at unity");
        expectWithinAbsoluteError(pR, 1.0f, 0.03f, "R matches L");
        const int folderIdx = s.tm->indexOf(folder);
        expect(s.engine.getMeters().getTrackPeakL(folderIdx) > -20.0f,
               "folder meter shows bus level while playing");

        // (2) フォルダ Vol -6.02dB (gain 0.5): 子だけ半分 → 0.25 + 0.5 = 0.75
        folder->setVolume(-6.0206f);
        runBlocks(s.engine, 4, &pL, &pR);
        runBlocks(s.engine, 4, &pL, &pR);   // 変更後の定常ブロックで測る
        expectWithinAbsoluteError(pL, 0.75f, 0.03f, "folder volume scales children only");
        folder->setVolume(0.0f);

        // (3) フォルダ Mute → 子が黙る (兄弟のみ 0.5)
        folder->setMuted(true);
        runBlocks(s.engine, 4, &pL, &pR);
        runBlocks(s.engine, 4, &pL, &pR);
        expectWithinAbsoluteError(pL, 0.5f, 0.03f, "folder mute silences its children");
        // メータの凍結防止 (回帰テスト): ミュートで fed されなくなったバスのメータは
        // 最後の値で止まらず減衰する。Peak (0.80 乗算 ≈ 0.5 秒で底) は 80 ブロックで -90 以下、
        // VU は時定数 300ms の追従なので同じ時間では途中 (-30dB 前後) — 凍結 (-6dB 付近) との
        // 区別には -20dB 閾値で十分
        runBlocks(s.engine, 80);
        expect(s.engine.getMeters().getTrackPeakL(folderIdx) <= -90.0f,
               "muted folder Peak decays instead of freezing");
        expect(s.engine.getMeters().getTrackVUL(folderIdx) <= -20.0f,
               "muted folder VU decays instead of freezing");
        folder->setMuted(false);

        // (4) フォルダ Solo → 配下の子だけが鳴る (0.5)
        folder->setSoloed(true);
        runBlocks(s.engine, 4, &pL, &pR);
        runBlocks(s.engine, 4, &pL, &pR);
        expectWithinAbsoluteError(pL, 0.5f, 0.03f, "folder solo plays only its children");
        folder->setSoloed(false);

        // (5) 兄弟の Solo → フォルダの子は黙る (0.5)
        sibling->setSoloed(true);
        runBlocks(s.engine, 4, &pL, &pR);
        runBlocks(s.engine, 4, &pL, &pR);
        expectWithinAbsoluteError(pL, 0.5f, 0.03f, "sibling solo silences folder children");
        sibling->setSoloed(false);

        // (5b) フォルダの Pan 左いっぱい → 子の R 成分が消える (L 1.0 / R 0.5 = 兄弟のみ)
        folder->setPan(-1.0f);
        runBlocks(s.engine, 4, &pL, &pR);
        runBlocks(s.engine, 4, &pL, &pR);
        expectWithinAbsoluteError(pL, 1.0f, 0.03f, "folder pan hard-left keeps L");
        expectWithinAbsoluteError(pR, 0.5f, 0.03f, "folder pan hard-left removes child from R");
        folder->setPan(0.0f);

        // (5c) フォルダの Rev 送り → リバーブウェットが加算されて出力が dry 合計を上回る
        folder->setReverbSend(1.0f);
        runBlocks(s.engine, 8, &pL, &pR);
        runBlocks(s.engine, 8, &pL, &pR);
        expect(pL > 1.02f, "folder reverb send adds wet on top of dry sum");
        folder->setReverbSend(0.0f);

        // (6) 書き出し (renderOfflineRange) も同じ規則: フォルダ Vol -6.02dB で 0.75
        s.engine.stop();
        folder->setVolume(-6.0206f);
        juce::AudioBuffer<float> out;
        s.engine.renderOfflineRange(1.0, 1.5, out);
        expect(out.getNumSamples() > 0, "offline render produced samples");
        const float mid = out.getSample(0, out.getNumSamples() / 2);
        expectWithinAbsoluteError(mid, 0.75f, 0.03f,
                                  "offline render routes children through folder bus");
        folder->setVolume(0.0f);
    }

    // 「ゼロクロス点でつなぐ」はフェードの角を近くの 0 へ少し動かすだけ。以前は遠い所を探していて、
    // 長いクロスフェードでは片方のフェードだけが 2 倍近い長さになり、つなぎ目の音が小さくなっていた
    void testZeroCrossingFades()
    {
        beginTest("zero crossing: the nearest one is found, in both directions");
        const double rates[] = { 44100.0, 48000.0, 96000.0, 192000.0 };
        const auto tone = [&](double rate, double freq, double secs, float level)
        {
            const auto f = tempDir.getChildFile("zc_" + juce::String((int) rate) + "_" + juce::String(freq) + "_" + juce::String(level) + ".wav"); f.deleteFile();
            juce::AudioBuffer<float> b(1, (int) (secs * rate));
            for (int i = 0; i < b.getNumSamples(); ++i) b.setSample(0, i, freq > 0.0 ? level * (float) std::sin(juce::MathConstants<double>::twoPi * freq * i / rate) : level);
            std::unique_ptr<juce::OutputStream> os = std::make_unique<juce::FileOutputStream>(f);
            auto w = juce::WavAudioFormat().createWriterFor(os, juce::AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(1).withBitsPerSample(24));
            w->writeFromAudioSampleBuffer(b, 0, b.getNumSamples());
            return f;
        };
        juce::AudioFormatManager fmt; fmt.registerBasicFormats();
        for (double rate : rates)
        {
            std::unique_ptr<juce::AudioFormatReader> r(fmt.createReaderFor(tone(rate, 100.0, 1.0, 0.5f)));
            for (double at : { 0.0531, 0.4988, 0.5012, 0.7777 })   // 100 Hz は 5ms ごとに 0 をまたぐ
            {
                const double back = std::fmod(at, 0.005), ahead = 0.005 - back;
                expectWithinAbsoluteError(ZeroCrossing::distance(r.get(), at, true),  back,  2.5 / rate);
                expectWithinAbsoluteError(ZeroCrossing::distance(r.get(), at, false), ahead, 2.5 / rate);
            }
            std::unique_ptr<juce::AudioFormatReader> flat(fmt.createReaderFor(tone(rate, 0.0, 0.2, 0.3f)));
            expect(ZeroCrossing::distance(flat.get(), 0.1, true) == 0.0 && ZeroCrossing::distance(flat.get(), 0.1, false) == 0.0, "none nearby: stays");
            expect(ZeroCrossing::distance(flat.get(), 0.0, true) == 0.0 && ZeroCrossing::distance(flat.get(), -1.0, true) == 0.0, "before the start");
        }
        expect(ZeroCrossing::distance(nullptr, 0.1, true) == 0.0);

        beginTest("zero crossing: a long automatic crossfade keeps its level");
        const auto a = tone(48000.0, 100.0, 3.0, 0.5f), flat = tone(48000.0, 0.0, 3.0, 0.25f);
        juce::AudioBuffer<float> plain, snapped;
        for (bool on : { false, true })
        {
            Scene s;
            auto* t = s.tm->addTrack({}, false); t->setVolume(0.0f); t->setPan(0.0f);
            for (auto* c : { t->addClipToLane0(a, 0.0, 2.0), t->addClipToLane0(flat, 1.0, 2.0) }) { c->setFadeInSecs(0.0); c->setFadeOutSecs(0.0); }
            AppSettings cfg; cfg.autoCrossfade = true; cfg.zeroCrossingFade = on; s.engine.setAppSettings(cfg);
            s.start(); s.engine.renderOfflineRange(0.0, 3.0, on ? snapped : plain);
        }
        float most = 0.0f;
        for (int i = 0; i < juce::jmin(plain.getNumSamples(), snapped.getNumSamples()); ++i) most = juce::jmax(most, std::abs(plain.getSample(0, i) - snapped.getSample(0, i)));
        expect(most < 0.01f, "only the corner moves: " + juce::String(most, 4));
    }

    void testEmptyRangeOfflineRender()
    {
        beginTest("offline render: sub-sample range returns a valid empty 2ch buffer");

        // endSec > startSec だが丸めで 0 サンプルになる極小範囲 (1µs < 半サンプル @48k)。
        // 最大ズームのルーラードラッグで作れる。旧実装は早期 return が outBuffer.setSize より
        // 前にあり、呼び出し側 (ExportEngine::render) に 0 チャンネルバッファがそのまま返って
        // writer の writeFromAudioSampleBuffer が debug で jassert していた (回帰テスト)。
        Scene s;
        s.tm->addTrack({}, false);
        s.start();

        juce::AudioBuffer<float> out;   // デフォルト構築 = 0ch (ExportEngine::render と同じ渡し方)
        s.engine.renderOfflineRange(0.0, 1.0e-6, out);
        expectEquals(out.getNumChannels(), 2, "empty range yields a 2-channel buffer");
        expectEquals(out.getNumSamples(),  0, "empty range yields 0 samples");
    }

    // アプリ音声取り込み (アプリケーショントラック) の統合テスト。writer (キャプチャスレッド)
    // の代わりにテストが ring へ push し、reader (audio thread) 側の経路 = 「モニタ返し合算後・
    // ミラー tap 前の voice 加算」を停止/再生ブランチの両方で固定する。
    // 録音に乗らないことは経路が構造的に別 (録音は inputChannelData を writer へ書く・
    // 取り込みは outputChannelData にしか触れない) なので個別検証しない。
    void testAppCaptureMix()
    {
        using Voice = AppAudioMix::Voice;
        auto makeVoices = [](std::initializer_list<std::shared_ptr<Voice>> vs)
        {
            auto out = std::make_shared<AppAudioMix::Voices>();
            for (auto& v : vs) out->push_back(v);
            return std::shared_ptr<const AppAudioMix::Voices>(out);
        };

        beginTest("app capture: voice mixes into output + mirror, honours gain, detaches");
        {
            AudioEngine engine;
            FakeAudioIODevice device;
            engine.audioDeviceAboutToStart(&device);

            auto ring = std::make_shared<StreamMirrorRing>();
            ring->reset(kSR);                    // キャプチャ側 SR = エンジン SR (ratio 1)
            auto voice = std::make_shared<Voice>();
            voice->ring = ring;
            voice->gainL.store(0.5f);
            voice->gainR.store(0.5f);
            engine.getAppAudio().setVoices(makeVoices({ voice }));
            expect(! engine.getAppAudio().isEmpty(), "hasAppCaptureVoices true after publish");

            auto mirror = std::make_shared<StreamMirrorRing>();
            engine.setMirrorRing(mirror);

            std::vector<float> inSilence((size_t) kBlock, 0.0f);
            const float* ins[2] = { inSilence.data(), inSilence.data() };
            std::vector<float> outL((size_t) kBlock), outR((size_t) kBlock);
            float* outs[2] = { outL.data(), outR.data() };

            auto pushConst = [&ring](int n)
            {
                std::vector<float> l((size_t) n, 0.8f), r((size_t) n, 0.4f);
                ring->push(l.data(), r.data(), n);
            };
            auto runBlock = [&] { engine.audioDeviceIOCallbackWithContext(ins, 2, outs, 2, kBlock, {}); };

            // (1) priming: 目標水位 (50ms) に達するまでは無音。最初の pull で primeFrom = 0 が確定する
            runBlock();
            expect(std::abs(outL[0]) < 1.0e-6f, "silent before any capture data");

            const int target = (int) (kSR * 0.05);   // reader の既定目標水位 = 2400 @48k
            pushConst(target);
            runBlock();
            expect(std::abs(outL[0] - 0.8f * 0.5f) < 1.0e-4f, "L = capture * gainL (stopped branch)");
            expect(std::abs(outR[0] - 0.4f * 0.5f) < 1.0e-4f, "R = capture * gainR (stopped branch)");

            // (2) ミラー (→OBS) にも乗る: ミラーの内容 = 最終出力 (取り込み音込み)
            {
                bool match = true;
                const juce::uint64 w = mirror->getWritePos();
                for (int i = 0; i < kBlock; ++i)
                {
                    if (mirror->sampleL(w - (juce::uint64) kBlock + (juce::uint64) i) != outL[(size_t) i]) match = false;
                    if (mirror->sampleR(w - (juce::uint64) kBlock + (juce::uint64) i) != outR[(size_t) i]) match = false;
                }
                expect(match, "mirror receives final output including capture audio");
            }

            // (3) ゲイン (トラック Vol 相当) の即時反映 (push/pull を釣り合わせて水位を保つ)
            voice->gainL.store(1.0f);
            voice->gainR.store(1.0f);
            pushConst(kBlock);
            runBlock();
            expect(std::abs(outL[0] - 0.8f) < 1.0e-4f, "gain change applies immediately");

            // (4) ミュート: 出力には乗らないがリングは読み進める (解除で現在の音から即復帰)
            voice->mute.store(true);
            pushConst(kBlock);
            runBlock();
            expect(std::abs(outL[0]) < 1.0e-6f, "muted voice is silent");
            voice->mute.store(false);
            pushConst(kBlock);
            runBlock();
            expect(std::abs(outL[0] - 0.8f) < 1.0e-4f, "unmute resumes at the current audio (ring kept flowing)");

            // (5) 枯渇 (ブラウザ一時停止相当): push 無しで水位が尽きると無音へ落ちる → 溜め直しで復帰
            for (int b = 0; b < 8; ++b) runBlock();
            expect(std::abs(outL[0]) < 1.0e-6f, "starved ring yields silence");
            pushConst(target);
            runBlock();
            expect(std::abs(outL[0] - 0.8f) < 1.0e-4f, "resumes after re-priming");

            // (6) 解除後は混ざらない
            engine.getAppAudio().setVoices(nullptr);
            expect(!! engine.getAppAudio().isEmpty(), "hasAppCaptureVoices false after detach");
            pushConst(kBlock);
            runBlock();
            expect(std::abs(outL[0]) < 1.0e-6f, "detached voices no longer mix");

            // (7) voice 差し替え (取り込み対象アプリの変更相当): 旧リングと同じ epoch (=1) の
            //     新リングを事前充填付きで登録しても、新 voice = 新 reader なので必ず溜め直し
            //     (priming) から始まる (stale readPos の持ち越しが構造的に無い)
            auto ring2 = std::make_shared<StreamMirrorRing>();
            ring2->reset(kSR);   // epoch 1 = 旧リングと同値 (衝突ケースを意図的に作る)
            {
                std::vector<float> l((size_t) 8000, 0.8f), r((size_t) 8000, 0.8f);
                ring2->push(l.data(), r.data(), 8000);
            }
            auto voice2 = std::make_shared<Voice>();
            voice2->ring = ring2;
            engine.getAppAudio().setVoices(makeVoices({ voice2 }));
            runBlock();
            expect(std::abs(outL[0]) < 1.0e-6f,
                   "fresh voice re-primes (no stale reader state carryover)");
            {
                std::vector<float> l((size_t) target, 0.8f), r((size_t) target, 0.8f);
                ring2->push(l.data(), r.data(), target);
            }
            runBlock();
            expect(std::abs(outL[0] - 0.8f) < 1.0e-4f, "fresh voice plays after re-priming");

            // (8) 複数 voice の合算とソロ規則 (voice 間): solo した voice だけが鳴る
            auto ring3 = std::make_shared<StreamMirrorRing>();
            ring3->reset(kSR);
            auto voice3 = std::make_shared<Voice>();
            voice3->ring = ring3;
            engine.getAppAudio().setVoices(makeVoices({ voice2, voice3 }));
            auto push3 = [&ring3](int n)
            {
                std::vector<float> l((size_t) n, 0.2f), r((size_t) n, 0.2f);
                ring3->push(l.data(), r.data(), n);
            };
            runBlock();                          // 両 voice の primeFrom 確定 (voice2 は継続 primed)
            push3(target);
            {
                std::vector<float> l((size_t) target + kBlock, 0.8f), r((size_t) target + kBlock, 0.8f);
                ring2->push(l.data(), r.data(), target + kBlock);
            }
            runBlock();
            expect(std::abs(outL[0] - 1.0f) < 1.0e-3f, "two voices sum (0.8 + 0.2)");
            voice3->solo.store(true);
            push3(kBlock);
            { std::vector<float> l((size_t) kBlock, 0.8f); ring2->push(l.data(), l.data(), kBlock); }
            runBlock();
            expect(std::abs(outL[0] - 0.2f) < 1.0e-3f, "soloed voice plays alone (other voice silenced)");

            // (9) INS チェーン: 取り込み音がトラックの FX (×2 ゲイン) を通り、
            //     マスターメータ (Peak) にも取り込み音が乗る (トータルレベル管理)
            voice3->solo.store(false);
            PluginChain chain;
            chain.addPlugin(std::make_unique<GainFakePlugin>(2.0f));
            chain.prepareToPlay(kSR, kBlock);
            voice2->chain = &chain;
            engine.getAppAudio().setVoices(makeVoices({ voice2 }));
            // リングには 0.8 の在庫 (目標水位分) が残っているので、読まれるのは 0.8 → ×2 = 1.6
            { std::vector<float> l((size_t) kBlock, 0.8f); ring2->push(l.data(), l.data(), kBlock); }
            runBlock();
            expect(std::abs(outL[0] - 1.6f) < 1.0e-3f, "INS chain applies to captured audio (0.8 x2)");
            expect(engine.getMeters().getPeakL() > 3.0f,
                   "master peak meter reflects captured audio (~+4 dBFS)");
            engine.getAppAudio().setVoices(nullptr);
        }

        beginTest("app capture: mixes on top of playback and follows track solo rules");
        {
            auto wav = tempDir.getChildFile("appcap_c05.wav");
            expect(writeMonoConstWav(wav, (int) kSR * 4, 0.5f), "source write");

            Scene s;
            auto* clipTrack = s.addConstTrack(wav, 4.0);
            s.start();

            auto ring = std::make_shared<StreamMirrorRing>();
            ring->reset(kSR);
            auto voice = std::make_shared<AppAudioMix::Voice>();
            voice->ring = ring;
            s.engine.getAppAudio().setVoices(makeVoices({ voice }));

            std::vector<float> inSilence((size_t) kBlock, 0.0f);
            const float* ins[2] = { inSilence.data(), inSilence.data() };
            std::vector<float> outL((size_t) kBlock), outR((size_t) kBlock);
            float* outs[2] = { outL.data(), outR.data() };
            auto runBlock = [&] { s.engine.audioDeviceIOCallbackWithContext(ins, 2, outs, 2, kBlock, {}); };
            auto pushConst = [&ring](int n)
            {
                std::vector<float> l((size_t) n, 0.8f), r((size_t) n, 0.8f);
                ring->push(l.data(), r.data(), n);
            };

            s.engine.play();
            runBlock();                              // primeFrom 確定
            pushConst((int) (kSR * 0.05));           // 目標水位ちょうどでプライム
            // デクリック過渡を流しつつ push/pull を釣り合わせる
            for (int b = 0; b < 10; ++b) { runBlock(); pushConst(kBlock); }
            runBlock();
            // クリップ 0.5 (mono→L/R 複製・center 減衰なし) + 取り込み 0.8 = 1.3
            expect(std::abs(outL[0] - 1.3f) < 0.01f, "L = clip + capture while playing");
            expect(std::abs(outR[0] - 1.3f) < 0.01f, "R = clip + capture while playing");

            // 通常トラックのソロ → ソロでない voice は黙る (クリップだけが鳴る)
            clipTrack->setSoloed(true);
            for (int b = 0; b < 10; ++b) { pushConst(kBlock); runBlock(); }
            expect(std::abs(outL[0] - 0.5f) < 0.01f, "track solo silences the app voice");

            // アプリ voice のソロ → 通常トラックが黙り voice だけが鳴る
            clipTrack->setSoloed(false);
            voice->solo.store(true);
            for (int b = 0; b < 12; ++b) { pushConst(kBlock); runBlock(); }
            expect(std::abs(outL[0] - 0.8f) < 0.01f, "app voice solo silences normal tracks");

            s.engine.getAppAudio().setVoices(nullptr);
        }
    }

    void testDiskStreamingDeterminism()
    {
        beginTest("disk streaming: output is bit-identical to direct read");
        // ストリーミング ON (先読みボイス経由・リングヒット行使) と OFF (従来の同期読み) で、
        // 再生出力がサンプル単位で完全一致することを確認する (FileStreamVoice の配線が出力を
        // 変えない = 決定論)。値が位置で変わる正弦波ソースを使い、誤読をサンプル差として検出する。
        auto wav = tempDir.getChildFile("stream_sine.wav");
        expect(writeMonoSineWav(wav, (int) (kSR * 2.0), 220.0), "sine source write");

        const int N = 120;   // 120 * 512 / 48000 ≈ 1.28s

        // OFF: ボイスを作らせない (start 前に無効化)
        Scene off;
        off.addConstTrack(wav, 2.0);
        off.engine.setDiskStreamingEnabled(false);
        off.start();
        off.engine.play();
        auto aOff = captureOutput(off.engine, N);

        // ON: ボイス生成 (既定 ON)。sleepEvery で先読みを行使し、リングヒット経路を通す。
        Scene on;
        on.addConstTrack(wav, 2.0);
        on.engine.setDiskStreamingEnabled(true);
        on.start();
        on.engine.play();
        auto bOn = captureOutput(on.engine, N, /*sleepEvery*/ 4);

        bool identical = true;
        float maxDiff = 0.0f;
        for (int ch = 0; ch < 2 && identical; ++ch)
            for (int i = 0; i < N * kBlock; ++i)
            {
                const float d = std::abs(aOff.getSample(ch, i) - bOn.getSample(ch, i));
                if (d > maxDiff) maxDiff = d;
                if (d > 1.0e-7f) { identical = false; break; }
            }
        expect(identical, "streaming ON output must equal streaming OFF (direct) output sample-for-sample");
        // ストリーミング ON でも有音 (ソースが届いている) ことを確認 (両方無音で一致する偽合格を防ぐ)
        expect(bOn.getMagnitude(0, 0, N * kBlock) > 0.1f, "streaming ON actually renders audio");
    }

    void testMulticoreDeterminism()
    {
        beginTest("multicore: output is bit-identical to single-thread");
        // 複数トラック (>= kMinTracksForThreads) を並列描画 (ワーカー強制起動) した出力が、
        // 単一スレッド処理とサンプル単位で完全一致することを確認する。produce(並列) + 直列 sum の
        // 再構成が、加算順を固定する限りスレッド数に依らずビット同一であることの担保。
        const int kTracks = 6;
        std::vector<juce::File> wavs;
        for (int k = 0; k < kTracks; ++k)
        {
            auto f = tempDir.getChildFile("mc_" + juce::String(k) + ".wav");
            expect(writeMonoSineWav(f, (int) (kSR * 1.5), 160.0 + 50.0 * k), "mc source write");
            wavs.push_back(f);
        }

        auto buildScene = [&] (Scene& s, bool multi, int workers)
        {
            for (int k = 0; k < kTracks; ++k)
            {
                auto* t = s.addConstTrack(wavs[(size_t) k], 1.5);
                t->setVolume(-2.0f * (float) k);                 // フェーダーをばらけさせる
                t->setPan((k % 2) ? 0.3f : -0.3f);               // パンもばらけさせる
                if (k == 2) t->setReverbSend(0.4f);              // リバーブ送りも経路に含める
            }
            s.engine.setForcedAudioWorkerCountForTests(workers); // start 前に固定
            s.engine.setMulticoreAudioEnabled(multi);
            s.start();
            s.engine.play();
        };

        const int N = 100;
        Scene off; buildScene(off, /*multi*/ false, /*workers*/ 0);
        auto aOff = captureOutput(off.engine, N);

        Scene on;  buildScene(on,  /*multi*/ true,  /*workers*/ 3);
        expect(on.engine.getAudioWorkerCount() == 3, "3 audio workers started (parallel path engaged)");
        auto bOn = captureOutput(on.engine, N, /*sleepEvery*/ 2);

        bool identical = true;
        for (int ch = 0; ch < 2 && identical; ++ch)
            for (int i = 0; i < N * kBlock; ++i)
                if (std::abs(aOff.getSample(ch, i) - bOn.getSample(ch, i)) > 1.0e-7f)
                    { identical = false; break; }
        expect(identical, "multicore output must equal single-thread output sample-for-sample");
        expect(bOn.getMagnitude(0, 0, N * kBlock) > 0.1f, "multicore path actually renders audio");
    }

    // ── 書き出しの複数コア化: 出力は 1 本で書き出したものとビット同一 (2026-12) ──
    // トラックごとの処理 (クリップ + プラグイン + 遅延補正) だけを並列にし、合算はトラック順に直列。
    // プラグイン (ゲイン) と遅延補正 (片方にだけ遅延プラグイン) も経路に含める
    void testMulticoreExportDeterminism()
    {
        beginTest("multicore export: output is bit-identical to single-thread export");
        const int kTracks = 6;
        std::vector<juce::File> wavs;
        for (int k = 0; k < kTracks; ++k)
        {
            auto f = tempDir.getChildFile("mcx_" + juce::String(k) + ".wav");
            expect(writeMonoSineWav(f, (int) (kSR * 1.5), 170.0 + 40.0 * k), "export source write");
            wavs.push_back(f);
        }
        auto render = [&](bool multi, int workers)
        {
            Scene s;
            for (int k = 0; k < kTracks; ++k)
            {
                auto* t = s.addConstTrack(wavs[(size_t) k], 1.5);
                t->setVolume(-1.5f * (float) k);
                t->setPan((k % 2) ? 0.4f : -0.25f);
                if (k == 1) t->setReverbSend(0.3f);
                if (k % 2 == 0) t->getPluginChain().addPlugin(std::make_unique<GainFakePlugin>(0.7f + 0.1f * (float) k));
                if (k == 3) t->getPluginChain().addPlugin(std::make_unique<LatencyFakePlugin>(333));   // PDC を行使
            }
            s.engine.setForcedAudioWorkerCountForTests(workers);
            s.engine.setMulticoreAudioEnabled(multi);
            s.start();
            juce::AudioBuffer<float> out;
            s.engine.renderOfflineRange(0.0, 1.5, out);
            return out;
        };
        const auto single = render(false, 0);
        const auto multi  = render(true, 3);
        expect(single.getNumSamples() == multi.getNumSamples() && single.getNumSamples() > 0, "same length");
        bool identical = single.getNumSamples() == multi.getNumSamples();
        for (int ch = 0; ch < 2 && identical; ++ch)
            for (int i = 0; i < single.getNumSamples(); ++i)
                if (single.getSample(ch, i) != multi.getSample(ch, i)) { identical = false; break; }
        expect(identical, "multicore export must equal single-thread export bit-for-bit");
        expect(multi.getMagnitude(0, 0, multi.getNumSamples()) > 0.1f, "export actually renders audio");
    }

    void testPlaybackRendersClip()
    {
        beginTest("playing: clip content reaches both output channels");
        auto wav = tempDir.getChildFile("c05.wav");
        expect(writeMonoConstWav(wav, (int)kSR, 0.5f), "source write");

        Scene s;
        s.addConstTrack(wav, 1.0);
        s.start();
        s.engine.play();

        float pl = 0, pr = 0;
        runBlocks(s.engine, 10, &pl, &pr);
        // mono クリップは L/R 複製・pan center は減衰なし・vol 0dB → ピークはほぼ 0.5
        expect(std::abs(pl - 0.5f) < 0.01f, "L peak ~0.5");
        expect(std::abs(pr - 0.5f) < 0.01f, "R peak ~0.5");

        // 再生位置がブロック数ぶん前進している (10 * 512 / 48000)
        const double expected = 10.0 * kBlock / kSR;
        expect(std::abs(s.engine.getCurrentPositionSeconds() - expected) < (kBlock / kSR) + 1e-6,
               "position advances by rendered blocks");
    }

    void testNotPlayingIsSilent()
    {
        beginTest("stopped: callback outputs silence and position holds");
        auto wav = tempDir.getChildFile("c05b.wav");
        expect(writeMonoConstWav(wav, (int)kSR, 0.5f), "source write");

        Scene s;
        s.addConstTrack(wav, 1.0);
        s.start();
        // play() しない
        auto peaks = runBlocks(s.engine, 4);
        expectEquals(peaks.getEnd(), 0.0f, "silent while stopped");
        expectEquals(s.engine.getCurrentPositionSeconds(), 0.0, "position unchanged");

        // 再生 → 停止後も無音に戻る
        s.engine.play();
        runBlocks(s.engine, 2);
        s.engine.stop();
        peaks = runBlocks(s.engine, 2);
        expectEquals(peaks.getEnd(), 0.0f, "silent after stop");
    }

    void testMuteAndSolo()
    {
        beginTest("mute / solo are honoured by the realtime mix");
        auto wavA = tempDir.getChildFile("a04.wav");
        auto wavB = tempDir.getChildFile("b02.wav");
        expect(writeMonoConstWav(wavA, (int)kSR, 0.4f), "source A write");
        expect(writeMonoConstWav(wavB, (int)kSR, 0.2f), "source B write");

        Scene s;
        auto* ta = s.addConstTrack(wavA, 1.0);
        auto* tb = s.addConstTrack(wavB, 1.0);
        s.start();
        s.engine.play();

        // 両方有効 → 0.4 + 0.2 = 0.6
        float pl = 0, pr = 0;
        runBlocks(s.engine, 3, &pl, &pr);
        expect(std::abs(pl - 0.6f) < 0.01f, "both tracks mix to ~0.6");

        // A を Mute → 0.2 のみ (Track::muted は atomic、再構築不要で即反映)
        ta->setMuted(true);
        runBlocks(s.engine, 3, &pl, &pr);
        expect(std::abs(pl - 0.2f) < 0.01f, "muted track drops out (~0.2)");
        ta->setMuted(false);

        // B を Solo → 0.2 のみ
        tb->setSoloed(true);
        runBlocks(s.engine, 3, &pl, &pr);
        expect(std::abs(pl - 0.2f) < 0.01f, "solo silences the other track (~0.2)");
    }

    // テイクレーンのソロを再生中に切り替えると、再生の準備をやり直した後は選んだテイクが鳴る。
    // (ヘッダ経由の切替で準備をやり直していなかった不具合の修正で、getPlayLaneIndex に
    //  一本化した再生レーンの決め方を固定する)
    void testTakeLaneSoloWhilePlaying()
    {
        beginTest("take-lane solo switches the playing lane after rebuild");
        auto wavA = tempDir.getChildFile("lane0.wav");
        auto wavB = tempDir.getChildFile("lane1.wav");
        expect(writeMonoConstWav(wavA, (int)kSR * 2, 0.4f), "source A write");
        expect(writeMonoConstWav(wavB, (int)kSR * 2, 0.2f), "source B write");

        Scene s;
        auto* t = s.addConstTrack(wavA, 2.0);
        auto* take = t->ensureLane(1);
        auto* c = take->addClip(wavB, 0.0, 2.0, s.fmt, s.tm->getThumbnailCache());
        c->setFadeInSecs(0.0); c->setFadeOutSecs(0.0);
        expectEquals(t->getPlayLaneIndex(), 0, "no solo -> lane 0");
        s.start();
        s.engine.play();

        float pl = 0, pr = 0;
        runBlocks(s.engine, 3, &pl, &pr);
        expect(std::abs(pl - 0.4f) < 0.01f, "lane 0 plays (~0.4)");

        take->soloed = true;
        expectEquals(t->getPlayLaneIndex(), 1, "soloed take -> lane 1");
        s.engine.invalidatePlayback();
        runBlocks(s.engine, 12);   // つなぎ処理の数ブロックを流す
        runBlocks(s.engine, 3, &pl, &pr);
        expect(std::abs(pl - 0.2f) < 0.01f, "soloed take plays (~0.2)");

        take->soloed = false;
        s.engine.invalidatePlayback();
        runBlocks(s.engine, 12);
        runBlocks(s.engine, 3, &pl, &pr);
        expect(std::abs(pl - 0.4f) < 0.01f, "back to lane 0 (~0.4)");
    }

    // ── クリック音は再生と書き出しで同じ波形になる ──
    // 合成とパンの計算は ClickSynth / PanLaw に 1 つだけ。再生側だけ・書き出し側だけの変更を防ぐ。
    void testClickPlaybackMatchesExport()
    {
        beginTest("click: playback and export produce the same samples");
        struct Case { int sound; bool accent; float rate; float pan; bool changes; };
        for (const auto& k : { Case { 0, true,  1.0f,  0.0f, false }, Case { 2, true,  2.0f, -0.4f, false },
                               Case { 4, false, 1.0f,  0.7f, true  }, Case { 5, true,  0.5f,  0.0f, true  },
                               Case { 0, true,  2.0f,  1.0f, true  } })
        {
            Scene s;
            auto* click = s.tm->addClickTrack();
            click->setVolume(-3.0f);
            click->setPan(k.pan);
            AppSettings cfg;
            cfg.initialBpm = 120.0;
            if (k.changes)
            {
                cfg.bpmChanges   = { { 0.0, 120.0 }, { 1.5, 93.7 } };
                cfg.meterChanges = { { 0, 4, 4 }, { 1, 3, 4 } };
            }
            s.engine.setAppSettings(cfg);
            s.engine.getMetronome().setBpm(120.0);
            s.engine.getMetronome().setBeatsPerBar(4);
            s.engine.getMetronome().setSound(k.sound);
            s.engine.getMetronome().setAccent(k.accent);
            s.engine.getMetronome().setRateMul(k.rate);
            s.engine.getMetronome().setPan(k.pan);
            s.start();

            const int blocks = 420;   // ~4.5 秒
            juce::AudioBuffer<float> live(2, blocks * kBlock), file;
            live.clear();
            s.engine.play();
            for (int b = 0; b < blocks; ++b)
            {
                float* ch[2] = { live.getWritePointer(0, b * kBlock), live.getWritePointer(1, b * kBlock) };
                s.engine.audioDeviceIOCallbackWithContext(nullptr, 0, ch, 2, kBlock, {});
            }
            s.engine.stop();
            s.engine.renderOfflineRange(0.0, blocks * kBlock / kSR, file, {}, {}, false, true);

            expectEquals(file.getNumSamples(), live.getNumSamples(), "same length");
            float maxDiff = 0.0f;
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < juce::jmin(live.getNumSamples(), file.getNumSamples()); ++i)
                    maxDiff = juce::jmax(maxDiff, std::abs(live.getSample(ch, i) - file.getSample(ch, i)));
            const juce::String name = "sound " + juce::String(k.sound) + " rate " + juce::String(k.rate)
                                    + " pan " + juce::String(k.pan);
            expect(maxDiff < 1.0e-6f, name + ": max diff " + juce::String(maxDiff, 8));
            expect(live.getMagnitude(0, live.getNumSamples()) > 0.1f, name + ": click is audible");
        }
    }

    // クリックが鳴り始めた位置 (サンプル)。矩形波 (Cowbell) の減衰の途中で、急に大きくなった所を数える
    static std::vector<int> clickOnsets(const juce::AudioBuffer<float>& b)
    {
        std::vector<int> r;
        float env = 0.0f;
        for (int i = 0; i < b.getNumSamples(); ++i)
        {
            const float a = std::abs(b.getSample(0, i));
            if (a > env * 1.3f + 0.01f && (r.empty() || i - r.back() > 60)) r.push_back(i);
            env = juce::jmax(a, env * 0.995f);
        }
        return r;
    }

    static juce::AudioBuffer<float> playToBuffer(AudioEngine& e, int blocks)
    {
        juce::AudioBuffer<float> out(2, blocks * kBlock);
        out.clear();
        for (int b = 0; b < blocks; ++b)
        {
            float* ch[2] = { out.getWritePointer(0, b * kBlock), out.getWritePointer(1, b * kBlock) };
            e.audioDeviceIOCallbackWithContext(nullptr, 0, ch, 2, kBlock, {});
        }
        return out;
    }

    void testClickTiming()
    {
        beginTest("click: one strike per beat when the tempo drops just before a beat");
        {
            Scene s;
            s.tm->addClickTrack()->setVolume(0.0f);
            AppSettings cfg;
            // 3 拍目 (72000 サンプル) の 100 サンプル前で 120 → 30 BPM。同じブロックの中で起きる
            cfg.bpmChanges = { { 0.0, 120.0 }, { 71900.0 / kSR, 30.0 } };
            s.engine.setAppSettings(cfg);
            s.engine.getMetronome().setSound(2);
            s.start();
            s.engine.play();
            auto live = playToBuffer(s.engine, 200);
            s.engine.stop();
            juce::AudioBuffer<float> file;
            s.engine.renderOfflineRange(0.0, 200 * kBlock / kSR, file, {}, {}, false, true);
            expectEquals((int) clickOnsets(file).size(), 4, "export: beats 0-3 once each");
            expectEquals((int) clickOnsets(live).size(), 4, "playback: beats 0-3 once each");
        }

        beginTest("click: un-soloing or un-muting in the middle of a beat waits for the next beat");
        {
            Scene s;
            auto wav = tempDir.getChildFile("click_other.wav");
            expect(writeMonoConstWav(wav, (int) (4 * kSR), 0.0f), "source write");
            auto* other = s.addConstTrack(wav, 4.0);
            s.tm->addClickTrack()->setVolume(0.0f);
            s.engine.getMetronome().setBpm(120.0);
            s.engine.getMetronome().setSound(2);
            s.start();
            s.engine.play();
            auto onlyAt = [&](int fromBlock, int blocks, int sample)
            {
                const auto on = clickOnsets(playToBuffer(s.engine, blocks));
                return on.size() == 1 && std::abs(on[0] - (sample - fromBlock * kBlock)) <= 1;
            };
            expect(onlyAt(0, 28, 0), "beat 0");                                       // 〜 0.30 秒
            other->setSoloed(true);
            playToBuffer(s.engine, 20);                                               // 〜 0.51 秒 (拍 1 は黙る)
            expect(clickOnsets(playToBuffer(s.engine, 22)).empty(), "silent while another track is soloed");
            other->setSoloed(false);                                                  // 0.75 秒 = 拍 1 の途中
            expect(onlyAt(70, 40, 48000), "un-solo: next beat only");                 // 〜 1.17 秒
            s.engine.getMetronome().setEnabled(false);
            playToBuffer(s.engine, 40);                                               // 〜 1.60 秒 (拍 3 は黙る)
            s.engine.getMetronome().setEnabled(true);
            expect(onlyAt(150, 45, 96000), "un-mute: next beat only");                // 〜 2.08 秒
        }
    }

    // 停止中に鳴らす音は、再生中と同じ音量・同じパンになる (以前は中央で約 3dB 小さかった)
    void testStoppedPreviewMatchesPlaybackLevel()
    {
        beginTest("stopped preview has the same level and pan as playback");
        for (float pan : { 0.0f, -0.5f, 1.0f })
        {
            auto wav = tempDir.getChildFile("preview_level.wav");
            expect(writeMonoConstWav(wav, (int) kSR, 0.0f), "source write");
            Scene s;
            auto* t = s.addConstTrack(wav, 1.0);
            t->getPluginChain().addPlugin(std::make_unique<GeneratorFakePlugin>(0.5f));
            t->setVolume(-6.0f);
            t->setPan(pan);
            s.start();
            float sL = 0, sR = 0, pL = 0, pR = 0;
            runBlocks(s.engine, 4, &sL, &sR);
            s.engine.play();
            runBlocks(s.engine, 10);
            runBlocks(s.engine, 4, &pL, &pR);
            expect(juce::jmax(pL, pR) > 0.2f, "playing: audible");
            expectWithinAbsoluteError(sL, pL, 1.0e-5f, "L, pan " + juce::String(pan));
            expectWithinAbsoluteError(sR, pR, 1.0e-5f, "R, pan " + juce::String(pan));
        }
    }

    // ── ソロ中は CLICK (メトロノーム) も黙る (要望 2026-07 の回帰テスト) ──
    // 旧実装はメトロノーム合成にソロ規則が無く、他トラックをソロにしても
    // クリックだけ鳴り続けていた。クリック自身をソロにした場合は鳴る。
    void testSoloSilencesClick()
    {
        beginTest("solo on another track silences the click (metronome)");
        auto wav = tempDir.getChildFile("clk_solo.wav");
        expect(writeMonoConstWav(wav, (int)(2 * kSR), 0.5f), "source write");

        Scene s;
        auto* inst  = s.addConstTrack(wav, 2.0);
        auto* click = s.tm->addClickTrack();
        click->setVolume(0.0f);   // クリック基本音量 = 0.5 (gain 1.0 × 0.5)
        s.start();                // preparePlayback で metronomeEnabled = 非ミュート
        s.engine.play();

        // (A) inst をソロ: クリックは鳴らず、出力は定数 0.5 のみ
        //     (拍 0 のクリックがソロブロックで抑止されることも兼ねて先に検証)
        inst->setSoloed(true);
        float pl = 0, pr = 0;
        runBlocks(s.engine, 10, &pl, &pr);
        expect(std::abs(pl - 0.5f) < 0.005f, "solo blocks the click (const 0.5 only)");

        // (B) ソロ解除: 次の拍 (0.5s) からクリックが混ざり、ピークが定数を超える
        inst->setSoloed(false);
        runBlocks(s.engine, 60, &pl, &pr);   // ~0.64s ぶん = 拍 0.5s を跨ぐ
        expect(pl > 0.55f, "click audible again after unsolo");

        // (C) CLICK 自身をソロ: クリックだけが鳴る = 拍でピークが立ち、拍間は無音
        //     (CLICK のソロが anySolo に含まれず inst が鳴り続けていたバグの回帰テスト)
        click->setSoloed(true);
        float maxPk = 0.0f, minPk = 1.0e9f;
        for (int i = 0; i < 60; ++i)
        {
            float a = 0, b = 0;
            runBlocks(s.engine, 1, &a, &b);
            maxPk = juce::jmax(maxPk, a);
            minPk = juce::jmin(minPk, a);
        }
        expect(maxPk > 0.3f,  "click audible when click itself is soloed");
        expect(minPk < 0.01f, "instrument silenced by click solo (quiet between beats)");
        click->setSoloed(false);
    }

    void testMultiTrackClipIndexRouting()
    {
        beginTest("multi-track / multi-clip routing via clipsByTrack index");
        // PlaybackSnapshot のトラック別インデックス (clipsByTrack / clipTracks) 経路の検証:
        // 複数トラック × 複数クリップで「正しいトラックの正しいクリップだけが鳴る」こと、
        // Mute / Solo / 両方の組み合わせが clipTracks ベースの判定で効くことを確認する。
        auto wavA1 = tempDir.getChildFile("idx_a1.wav");   // Track A クリップ1 = 0.1
        auto wavA2 = tempDir.getChildFile("idx_a2.wav");   // Track A クリップ2 = 0.3
        auto wavB  = tempDir.getChildFile("idx_b.wav");    // Track B = 0.2
        auto wavC  = tempDir.getChildFile("idx_c.wav");    // Track C = 0.15 (常時 Mute)
        expect(writeMonoConstWav(wavA1, (int)kSR, 0.1f),  "source A1 write");
        expect(writeMonoConstWav(wavA2, (int)kSR, 0.3f),  "source A2 write");
        expect(writeMonoConstWav(wavB,  (int)kSR, 0.2f),  "source B write");
        expect(writeMonoConstWav(wavC,  (int)kSR, 0.15f), "source C write");

        Scene s;
        auto* ta = s.addConstTrack(wavA1, 0.5);            // クリップ1 [0, 0.5)
        auto* a2 = ta->addClip(wavA2, 0.5, 0.5);           // クリップ2 [0.5, 1.0) 同一トラック
        a2->setFadeInSecs(0.0); a2->setFadeOutSecs(0.0);
        auto* tb = s.addConstTrack(wavB, 1.0);
        auto* tc = s.addConstTrack(wavC, 1.0);
        tc->setMuted(true);                                // 構築時から Mute (active 収集から除外)
        s.start();
        s.engine.play();

        // t≈0: A クリップ1 + B (C は Mute) → 0.1 + 0.2 = 0.3
        float pl = 0, pr = 0;
        runBlocks(s.engine, 3, &pl, &pr);
        expect(std::abs(pl - 0.3f) < 0.01f, "t~0: A clip1 + B mix to ~0.3");

        // 後半へシーク: 同一トラックの 2 つ目のクリップに切り替わる → 0.3 + 0.2 = 0.5
        s.engine.setPosition(0.6);
        runBlocks(s.engine, 3, &pl, &pr);
        expect(std::abs(pl - 0.5f) < 0.01f, "t~0.6: A clip2 + B mix to ~0.5");

        // B を Solo → B のみ (~0.2)。clipTracks ベースの Solo 判定
        tb->setSoloed(true);
        runBlocks(s.engine, 3, &pl, &pr);
        expect(std::abs(pl - 0.2f) < 0.01f, "solo B: only B audible (~0.2)");
        tb->setSoloed(false);

        // A を Solo → A クリップ2 のみ (~0.3)
        ta->setSoloed(true);
        runBlocks(s.engine, 3, &pl, &pr);
        expect(std::abs(pl - 0.3f) < 0.01f, "solo A: only A clip2 audible (~0.3)");

        // Solo 中の A を Mute → Mute が優先され無音 (B は非 Solo で除外)
        ta->setMuted(true);
        auto peaks = runBlocks(s.engine, 3);
        expectEquals(peaks.getEnd(), 0.0f, "muted solo track yields silence");
    }

    void testClearPlaybackBarrier()
    {
        beginTest("clearPlayback: returns promptly and callback stays safe");
        auto wav = tempDir.getChildFile("c05c.wav");
        expect(writeMonoConstWav(wav, (int)kSR, 0.5f), "source write");

        Scene s;
        s.addConstTrack(wav, 1.0);
        s.start();
        s.engine.play();
        runBlocks(s.engine, 2);

        // audio thread が居ないので旧スナップショットは即時 drain される (テストが
        // ハングせず完走すること自体が 500ms バリアの検証)
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        s.engine.clearPlayback();
        expect(juce::Time::getMillisecondCounterHiRes() - t0 < 400.0,
               "clearPlayback returns without waiting for the timeout");

        // スナップショット切替直後は旧音からのデクリック・クロスフェードが入る (仕様)。
        // フェードを流し切ってから無音を確認する
        runBlocks(s.engine, 10);
        auto peaks = runBlocks(s.engine, 3);
        expectEquals(peaks.getEnd(), 0.0f, "silent after clearPlayback (post declick)");
    }

    void testDeferredDestructionRebuild()
    {
        beginTest("deferClipDestruction + invalidatePlayback while playing");
        auto wav = tempDir.getChildFile("c05d.wav");
        expect(writeMonoConstWav(wav, (int)kSR, 0.5f), "source write");

        Scene s;
        auto* t = s.addConstTrack(wav, 1.0);
        s.start();
        s.engine.play();
        runBlocks(s.engine, 2);

        // 破棄系編集の経路を再現: クリップを lane から外し、所有権を遅延破棄へ渡してから
        // invalidatePlayback (再生中なので即 rebuild)。コールバックは無音になり、クラッシュしない
        auto* lane = t->getLane(0);
        expect(lane != nullptr && !lane->clips.empty(), "lane has the clip");
        std::vector<std::unique_ptr<AudioClip>> removed;
        removed.push_back(std::move(lane->clips[0]));
        lane->clips.erase(lane->clips.begin());
        s.engine.deferClipDestruction(std::move(removed));
        s.engine.invalidatePlayback();

        // 切替デクリックを流し切ってから判定 (clearPlayback と同様)
        runBlocks(s.engine, 10);
        auto peaks = runBlocks(s.engine, 3);
        expectEquals(peaks.getEnd(), 0.0f, "silent after the clip was removed (post declick)");
    }

    // ── shutdown が遅延破棄待ちクリップを解放する (crash id37 の回帰テスト) ──
    // pendingGraveyard のクリップが ~AudioEngine のメンバ破棄まで残ると、MainComponent では
    // trackManager (thumbnail が参照する thumbnailCache スレッドの所有者) が先に破棄されるため
    // ~AudioThumbnail → removeTimeSliceClient が破棄済みスレッドを触る UAF になる。
    // ~MainComponent 本体が trackManager 生存中に呼ぶ shutdown() で解放されることを固定する。
    void testShutdownReleasesPendingGraveyard()
    {
        beginTest("shutdown releases deferred clips (dtor-order UAF guard)");
        auto wav = tempDir.getChildFile("c05g.wav");
        expect(writeMonoConstWav(wav, (int)kSR, 0.5f), "source write");

        Scene s;
        auto* t = s.addConstTrack(wav, 1.0);
        s.start();

        // クリップを lane から外して遅延破棄へ渡すが、preparePlayback は挟まない
        // (= スナップショットの graveyard へ移らず pendingGraveyard に残ったまま終了、を再現)
        auto* lane = t->getLane(0);
        expect(lane != nullptr && !lane->clips.empty(), "lane has the clip");
        std::vector<std::unique_ptr<AudioClip>> removed;
        removed.push_back(std::move(lane->clips[0]));
        lane->clips.erase(lane->clips.begin());
        s.engine.deferClipDestruction(std::move(removed));
        expectEquals((int) s.engine.getPendingGraveyardSizeForTests(), 1, "clip is pending");

        s.engine.shutdown();
        expectEquals((int) s.engine.getPendingGraveyardSizeForTests(), 0,
                     "shutdown must release deferred clips while the thumbnail cache is alive");
    }

    // ── preparePlayback の再構築は prepare 済みチェーンを再 prepare しない ──
    // 旧実装は再生中編集の再構築のたびに全チェーンへ無条件 prepareToPlay を呼び、
    // chainLock 保持下の重いフル再初期化 (releaseResources → prepareToPlay) を audio thread の
    // processBlock が待って全トラックの音が止まっていた (プラグイン挿入時のみ発生する回帰テスト)。
    // SR/blockSize が変わった時は従来どおり再 prepare されることも固定する。
    void testRebuildSkipsPreparedChains()
    {
        beginTest("preparePlayback rebuild skips already-prepared chains");
        auto wav = tempDir.getChildFile("c05p.wav");
        expect(writeMonoConstWav(wav, (int)kSR, 0.5f), "source write");

        Scene s;
        auto* t = s.addConstTrack(wav, 1.0);
        auto trackPlug  = std::make_unique<PrepareCountFakePlugin>();
        auto masterPlug = std::make_unique<PrepareCountFakePlugin>();
        auto* tp = trackPlug.get();
        auto* mp = masterPlug.get();
        t->getPluginChain().addPlugin(std::move(trackPlug));
        s.engine.getMasterChain().addPlugin(std::move(masterPlug));
        s.start();

        expect(tp->prepareCount >= 1, "track plugin prepared at start");
        expect(mp->prepareCount >= 1, "master plugin prepared at start");
        const int tc = tp->prepareCount, mc = mp->prepareCount;

        // 再生中編集の再構築を模す: 同じ SR/blockSize での preparePlayback は prepare を呼ばない
        s.engine.play();
        s.engine.preparePlayback(*s.tm);
        s.engine.preparePlayback(*s.tm);
        expectEquals(tp->prepareCount, tc, "rebuild does not re-prepare track chain");
        expectEquals(mp->prepareCount, mc, "rebuild does not re-prepare master chain");

        // releaseResources 後 (prepared フラグが落ちる) は再 prepare される (従来動作の維持)
        t->getPluginChain().releaseResources();
        s.engine.preparePlayback(*s.tm);
        expectEquals(tp->prepareCount, tc + 1, "released chain is re-prepared on rebuild");
    }

    // ── 録音レイテンシ補正: デバイス報告値 + 手動オフセットの合成 ──
    void testRecordingLatencyComp()
    {
        beginTest("recording latency comp = device round trip + manual offset");
        AudioEngine engine;
        FakeAudioIODevice dev;
        dev.inLatency  = 480;   // 10ms @48k
        dev.outLatency = 960;   // 20ms @48k
        engine.audioDeviceAboutToStart(&dev);

        expectWithinAbsoluteError(engine.getLatency().getRoundTripSecs(), 0.030, 1e-9);

        engine.getLatency().setPreference(true, 5.0);
        expectWithinAbsoluteError(engine.getLatency().getRecordingSecs(), 0.035, 1e-9);

        engine.getLatency().setPreference(false, 12.0);   // 自動 OFF は手動分のみ
        expectWithinAbsoluteError(engine.getLatency().getRecordingSecs(), 0.012, 1e-9);

        engine.getLatency().setPreference(true, -40.0);   // 手動マイナスで自動分を打ち消せる
        expectWithinAbsoluteError(engine.getLatency().getRecordingSecs(), -0.010, 1e-9);

        engine.audioDeviceStopped();
    }

    // 先読みで遅れるプラグインがあると伴奏は遅れて聞こえる。歌う人はそれに合わせるので、録音も
    // クリックも同じ量を見込まないと曲とずれる。聞こえた音をそのまま入力へ戻して確かめる
    void testRecordingFollowsWhatTheSingerHears()
    {
        auto wav = tempDir.getChildFile("tick.wav");
        {
            juce::AudioBuffer<float> b(1, (int) (4 * kSR));
            b.clear();
            b.setSample(0, (int) kSR, 0.9f);                    // 1.0 秒に 1 サンプルだけの音
            juce::WavAudioFormat waf;
            std::unique_ptr<juce::OutputStream> os = std::make_unique<juce::FileOutputStream>(wav);
            std::unique_ptr<juce::AudioFormatWriter> w(waf.createWriterFor(os, juce::AudioFormatWriterOptions{}
                .withSampleRate(kSR).withNumChannels(1).withBitsPerSample(32)
                .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint)));
            w->writeFromAudioSampleBuffer(b, 0, b.getNumSamples());
        }
        struct Case { int track, master; bool automatic; };
        for (const auto& k : { Case { 0, 0, true }, Case { 3000, 0, true }, Case { 0, 5000, true },
                               Case { 3000, 5000, true }, Case { 3000, 5000, false } })
        {
            const juce::String name = "plug-in delay " + juce::String(k.track) + " + " + juce::String(k.master);
            beginTest("recording lines up with what was heard: " + name + (k.automatic ? "" : " (automatic off)"));
            Scene s;
            s.device.inLatency = kBlock;                        // 出た音は次のブロックで入力へ戻る
            auto* backing = s.addConstTrack(wav, 4.0);
            if (k.track > 0)  backing->getPluginChain().addPlugin(std::make_unique<LatencyFakePlugin>(k.track));
            if (k.master > 0) s.engine.getMasterChain().addPlugin(std::make_unique<LatencyFakePlugin>(k.master));
            auto* voice = s.tm->addTrack({}, false);
            voice->setRecArmed(true);
            s.engine.getLatency().setPreference(k.automatic, 0.0);
            s.start();
            expectWithinAbsoluteError(s.engine.getLatency().getPlaybackSecs(), (k.track + k.master) / kSR, 1.0e-9);

            RecordingManager mgr(s.engine, *s.tm, s.fmt);
            auto recDir = tempDir.getChildFile("heard_rec");
            mgr.getAudioFolder = [recDir] { return recDir; };
            mgr.setBitDepth(32);
            expect(mgr.startRecording(0.0, 0.0), "recording starts");
            s.engine.play();
            juce::AudioBuffer<float> heard(2, kBlock), out(2, kBlock);
            heard.clear();
            for (int i = 0; i < 170; ++i)
            {
                out.clear();
                const float* in[1] = { heard.getReadPointer(0) };
                float* ch[2] = { out.getWritePointer(0), out.getWritePointer(1) };
                s.engine.audioDeviceIOCallbackWithContext(in, 1, ch, 2, kBlock, {});
                heard.makeCopyOf(out);
            }
            mgr.stopRecording(s.engine.getCurrentPositionSeconds());
            s.engine.stop();

            auto* lane = voice->getLane(0);
            expect(lane->clips.size() == 1, "one clip");
            if (lane->clips.empty()) continue;
            auto* c = lane->clips.front().get();
            std::unique_ptr<juce::AudioFormatReader> r(s.fmt.createReaderFor(c->getFile()));
            juce::AudioBuffer<float> rec(1, (int) r->lengthInSamples);
            r->read(&rec, 0, rec.getNumSamples(), 0, true, false);
            int peakAt = 0;
            for (int i = 0; i < rec.getNumSamples(); ++i)
                if (rec.getSample(0, i) > rec.getSample(0, peakAt)) peakAt = i;
            const double onTimeline = c->getStartPosition() - c->getFileOffset() + peakAt / kSR;
            const double expected = k.automatic ? 1.0 : 1.0 + (k.track + k.master + kBlock) / kSR;
            expectWithinAbsoluteError(onTimeline, expected, 1.5 / kSR);
        }

        beginTest("click: plays together with tracks delayed by plug-ins, and rings out when switched off");
        {
            Scene s;
            auto* backing = s.addConstTrack(wav, 4.0);
            backing->getPluginChain().addPlugin(std::make_unique<LatencyFakePlugin>(3000));
            s.engine.getMasterChain().addPlugin(std::make_unique<LatencyFakePlugin>(5000));
            s.tm->addClickTrack()->setVolume(0.0f);
            s.engine.getMetronome().setBpm(60.0);
            s.engine.getMetronome().setSound(2);
            s.start();
            s.engine.play();
            auto live = playToBuffer(s.engine, 40);
            s.engine.getMetronome().setEnabled(false);                // 1 拍目の音は遅延の途中 → 最後まで出る
            auto rest = playToBuffer(s.engine, 60);
            const auto on = clickOnsets(live);
            expect(! on.empty() && std::abs(on.front() - 8000) <= 1, "first beat is delayed by 8000 samples");
            expect(on.size() == 1, "one strike");
            s.engine.getMetronome().setEnabled(true);
            backing->setMuted(true);
            auto later = playToBuffer(s.engine, 60);
            expect(clickOnsets(rest).empty() || clickOnsets(rest).front() > 0, "no stray strike");
            expect(later.getMagnitude(0, later.getNumSamples()) > 0.1f, "clicks again after switching on");
        }
    }

    // ── 録音書き込みゲート: カウントイン遡及録音 + ループラップ後の継続 ──
    // recordingWriteFromSecs (書き込み開始) と recordingStartSecs (パンチインミュート位置) の
    // 分離、およびラップ時にゲートがループ頭へ移動することを実コールバック駆動で検証する。
    // ゲートが動かないと 2 周目以降「ループ頭〜録音開始位置」が録られず、テイクのスライスが
    // 累積的にずれる (本番で起きた回帰)
    void testRecordingWriteGate()
    {
        beginTest("recording write gate: count-in retro capture + keeps writing across loop wrap");
        const double blockSecs = (double)kBlock / kSR;

        Scene s;
        s.start();   // トラック/クリップ無しで再生だけ回す (録音ブランチは入力から書く)

        // 実 ThreadedWriter (録音ターゲット登録には非 null writer が必要)
        juce::TimeSliceThread bg("RecGateTestThread");
        bg.startThread();
        auto wav = tempDir.getChildFile("gate.wav");
        std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> tw;
        {
            juce::WavAudioFormat waf;
            using SF = juce::AudioFormatWriterOptions::SampleFormat;
            auto wopts = juce::AudioFormatWriterOptions{}
                             .withSampleRate(kSR).withNumChannels(1)
                             .withBitsPerSample(32).withSampleFormat(SF::floatingPoint);
            wav.deleteFile();
            auto fos = std::make_unique<juce::FileOutputStream>(wav);
            expect(fos->openedOk(), "writer stream open");
            std::unique_ptr<juce::OutputStream> os = std::move(fos);
            std::unique_ptr<juce::AudioFormatWriter> w(waf.createWriterFor(os, wopts));
            expect(w != nullptr, "writer create");
            tw = std::make_unique<juce::AudioFormatWriter::ThreadedWriter>(w.release(), bg, 65536);
        }
        s.engine.getRecordingFeed().setTargets({ { tw.get(), nullptr, 0, false } });

        // ── A: カウントイン遡及録音 (writeFrom 0.2 < recStart 0.5) ──
        // 再生 0.0 から開始し、書き込みは 0.2 から (R 位置 0.5 を待たない)
        s.engine.getRecordingFeed().setActive(true, 0.5, 0.2);
        s.engine.setPosition(0.0);
        s.engine.play();
        const int blocksA = 94;   // ~1.0s
        runBlocksWithInput(s.engine, blocksA, 0.25f);
        const double elapsedA  = blocksA * blockSecs;
        const double recordedA = (double)s.engine.getRecordingFeed().getSampleCount() / kSR;
        expectWithinAbsoluteError(recordedA, elapsedA - 0.2, 2.0 * blockSecs);
        s.engine.stop();
        s.engine.getRecordingFeed().setActive(false);

        // ── B: ループ内の途中から録音 → ラップ後も書き続ける (ゲートがループ頭へ移動) ──
        // loop [0.3, 0.8] / recStart = writeFrom = 0.5 / 再生は 0.45 から
        s.engine.setLoopRange(0.3, 0.8, true);
        s.engine.getRecordingFeed().setActive(true, 0.5, 0.5);
        s.engine.setPosition(0.45);
        s.engine.play();
        const int blocksB = 60;   // ~0.64s (途中で 0.8 → 0.3 へ 1 回ラップ)
        runBlocksWithInput(s.engine, blocksB, 0.25f);
        const double elapsedB  = blocksB * blockSecs;
        const double recordedB = (double)s.engine.getRecordingFeed().getSampleCount() / kSR;
        // 期待値 = 全駆動時間 − ゲート前 (0.45 → 0.5 の 0.05s)。ラップ後 (0.3 → ...) も
        // 全て録音される。ゲートが移動しない旧バグでは 0.3 → 0.5 が毎周欠けて大きく下回る
        expectWithinAbsoluteError(recordedB, elapsedB - 0.05, 3.0 * blockSecs);
        s.engine.stop();
        s.engine.getRecordingFeed().setActive(false);
        s.engine.setLoopRange(0.0, 0.0, false);

        // 後始末 (teardown バリアは audio thread 不在のため即時)
        s.engine.getRecordingFeed().setTargets({});
        tw.reset();
        bg.stopThread(2000);
        expect(wav.existsAsFile() && wav.getSize() > 0, "recorded file has data");
    }

    void testRecordingFirstWriteMarker()
    {
        // 回帰テスト: 録音ターゲットの登録は play() 後の message thread で行われるため、
        // 再生開始〜登録完了の 0〜数ブロックはファイルに書かれない (ファイル先頭が writeFrom
        // より遅れる)。旧実装は「ファイル先頭 = writeFrom」仮定で配置しており、その取りこぼし
        // 分だけクリップ内容が手前へずれていた (Q リテイクで並べたテイクがブロック粒度で
        // ランダムにずれて見えた報告の原因)。エンジンの実書き込み開始マーカー
        // (getRecordingFirstWritePosSecs) を使う修正で、登録が遅れても時間対応が正確になる。
        beginTest("recording: placement uses actual first-write position (late target registration)");
        const double blockSecs = (double)kBlock / kSR;

        Scene s;
        s.start();

        RecordingManager mgr(s.engine, *s.tm, s.fmt);
        auto recDir = tempDir.getChildFile("firstwrite_rec");
        mgr.getAudioFolder = [recDir] { return recDir; };

        auto* track = s.tm->addTrack({}, false);
        track->setRecArmed(true);

        // ── 通常録音: 再生を先に回してから録音登録 (登録遅れ 4 ブロックを模擬) ──
        const int lateBlocks = 4;
        s.engine.setPosition(1.0);
        s.engine.play();
        runBlocksWithInput(s.engine, lateBlocks, 0.25f);   // 登録前 = まだ書かれない
        expect(mgr.startRecording(1.0, 1.0), "recording starts");
        runBlocksWithInput(s.engine, 40, 0.25f);
        mgr.stopRecording(s.engine.getCurrentPositionSeconds());
        s.engine.stop();

        // クリップ左端は実ファイル先頭 (1.0 + 4 ブロック) に置かれ fileOffset は 0 (comp 0)。
        // 旧実装は start=1.0 / fileOffset=0 で内容が 4 ブロック手前にずれていた
        const double expFileStart = 1.0 + lateBlocks * blockSecs;
        auto* lane0 = track->getLane(0);
        expect(lane0 != nullptr && lane0->clips.size() == 1, "one clip on lane 0");
        if (lane0 != nullptr && !lane0->clips.empty())
        {
            auto* c = lane0->clips.front().get();
            expectWithinAbsoluteError(c->getStartPosition(), expFileStart, blockSecs * 1.5);
            expectWithinAbsoluteError(c->getFileOffset(), 0.0, 1e-6);
        }

        // ── Q リテイクの「テイクを残す」(takesOnly): テイクレーンにも同じ規則で置かれ、
        //    Lane 0 は触らない (配置式が通常停止と一致するパリティの担保) ──
        s.engine.setPosition(3.0);
        s.engine.play();
        runBlocksWithInput(s.engine, lateBlocks, 0.25f);
        expect(mgr.startRecording(3.0, 3.0), "second recording starts");
        runBlocksWithInput(s.engine, 40, 0.25f);
        mgr.stopRecording(s.engine.getCurrentPositionSeconds(), /*takesOnly*/ true);
        s.engine.stop();

        expect(lane0 != nullptr && lane0->clips.size() == 1, "takesOnly leaves lane 0 untouched");
        AudioClip* take = nullptr;
        for (int li = 1; li < track->getLaneCount(); ++li)
            if (auto* l = track->getLane(li))
                for (auto& cp : l->clips)
                    if (cp->getStartPosition() > 2.0) take = cp.get();
        expect(take != nullptr, "takesOnly placed the take on a take lane");
        if (take != nullptr)
        {
            expectWithinAbsoluteError(take->getStartPosition(), 3.0 + lateBlocks * blockSecs,
                                      blockSecs * 1.5);
            expectWithinAbsoluteError(take->getFileOffset(), 0.0, 1e-6);
        }
    }

    void testTracksRecordedTogetherStartTogether()
    {
        // 回帰テスト: 同時録音の 2 本目以降は、ファイルを用意している間に進んだ分だけ書き始めが
        // 遅れ、音が手前へずれていた。1 本用意するたびに音声処理を 3 ブロック進めて再現する
        beginTest("tracks recorded together start together and stay in time");
        Scene s;
        s.start();
        RecordingManager mgr(s.engine, *s.tm, s.fmt);
        mgr.setBitDepth(32);
        for (int i = 0; i < 3; ++i) s.tm->addTrack({}, i == 1)->setRecArmed(true);

        auto run = [&] (int blocks)   // 入力の値 = その瞬間の再生位置 (秒)
        {
            juce::AudioBuffer<float> in(1, kBlock), out(2, kBlock);
            for (int b = 0; b < blocks; ++b)
            {
                const double pos = s.engine.getCurrentPositionSeconds();
                for (int i = 0; i < kBlock; ++i) in.setSample(0, i, (float) (pos + i / kSR));
                const float* ins[1] = { in.getReadPointer(0) };
                float* outs[2] = { out.getWritePointer(0), out.getWritePointer(1) };
                s.engine.audioDeviceIOCallbackWithContext(ins, 1, outs, 2, kBlock, {});
            }
        };
        auto recDir = tempDir.getChildFile("together");
        mgr.getAudioFolder = [&, recDir] { run(3); return recDir; };

        s.engine.setPosition(0.5);
        s.engine.play();
        expect(mgr.startRecording(0.5, 0.5), "recording starts");
        run(40);
        mgr.stopRecording(s.engine.getCurrentPositionSeconds());
        s.engine.stop();

        juce::int64 length = -1;
        for (int i = 0; i < 3; ++i)
        {
            auto* lane = s.tm->getTrack(i)->getLane(0);
            expectEquals((int) lane->clips.size(), 1);
            if (lane->clips.empty()) continue;
            auto* c = lane->clips.front().get();
            std::unique_ptr<juce::AudioFormatReader> r(s.fmt.createReaderFor(c->getFile()));
            expect(r != nullptr, "file opens");
            if (r == nullptr) continue;
            juce::AudioBuffer<float> one(2, 1);
            r->read(&one, 0, 1, (juce::int64) std::llround((c->getFileOffset() + 0.2) * kSR), true, true);
            expectWithinAbsoluteError((double) one.getSample(0, 0), c->getStartPosition() + 0.2, 2.0 / kSR);
            if (length < 0) length = r->lengthInSamples;
            expectEquals(r->lengthInSamples, length, "same length");
        }
    }

    void testLoopTakesWithLateFile()
    {
        // 回帰テスト: ループ録音で録音ファイルの準備が再生開始より遅れると、全テイクの中身が
        // 遅れた分だけ手前へずれていた。入力の値 = その瞬間の再生位置 (秒) にして、
        // 各テイクの左端で「その位置で歌った音」が鳴ることを確かめる
        beginTest("loop recording: every take stays in time when the file starts late");
        const double blockSecs = (double) kBlock / kSR;
        const double loopStart = 0.25, loopEnd = loopStart + 30 * blockSecs;

        for (const bool placeWhileRecording : { true, false })
        {
            Scene s;
            s.start();
            RecordingManager mgr(s.engine, *s.tm, s.fmt);
            auto recDir = tempDir.getChildFile(placeWhileRecording ? "late_loop_a" : "late_loop_b");
            mgr.getAudioFolder = [recDir] { return recDir; };
            mgr.setBitDepth(32);
            auto* track = s.tm->addTrack({}, false);
            track->setRecArmed(true);

            int wraps = 0;
            auto run = [&] (int blocks)
            {
                juce::AudioBuffer<float> in(1, kBlock), out(2, kBlock);
                for (int b = 0; b < blocks; ++b)
                {
                    const double pos = s.engine.getCurrentPositionSeconds();
                    for (int i = 0; i < kBlock; ++i)
                        in.setSample(0, i, (float) (pos + i / kSR));
                    const float* ins[1] = { in.getReadPointer(0) };
                    float* outs[2] = { out.getWritePointer(0), out.getWritePointer(1) };
                    s.engine.audioDeviceIOCallbackWithContext(ins, 1, outs, 2, kBlock, {});
                    if (placeWhileRecording && s.engine.getLoopWrapCount() > wraps)
                    {
                        ++wraps;
                        mgr.onLoopWrap();
                    }
                }
            };

            s.engine.setLoopRange(loopStart, loopEnd, true);
            s.engine.setPosition(loopStart);
            s.engine.play();
            run(4);   // 登録前 = まだ書かれない
            expect(mgr.startRecording(loopStart, loopStart, true, loopStart, loopEnd), "recording starts");
            run(30 + 30 + 10);
            mgr.stopRecording(s.engine.getCurrentPositionSeconds());
            s.engine.stop();

            int takes = 0;
            for (int li = 0; li < track->getLaneCount(); ++li)
                for (auto& c : track->getLane(li)->clips)
                {
                    std::unique_ptr<juce::AudioFormatReader> r(s.fmt.createReaderFor(c->getFile()));
                    expect(r != nullptr, "take file opens");
                    if (r == nullptr) continue;
                    // クリップの中ほどを 2 か所 (ループの継ぎ目のブロックを避ける)
                    for (const double frac : { 0.3, 0.7 })
                    {
                        const double at = c->getDuration() * frac;
                        juce::AudioBuffer<float> one(1, 1);
                        r->read(&one, 0, 1, (juce::int64) std::llround((c->getFileOffset() + at) * kSR), true, false);
                        expectWithinAbsoluteError((double) one.getSample(0, 0), c->getStartPosition() + at, 2.0 / kSR);
                    }
                    ++takes;
                }
            expectEquals(takes, 4, "three takes and the copy on the main lane");
        }
    }

    void testRetroFirstWriteMarker()
    {
        // 遡及録音 (retro) 側の実書き込み開始マーカー。retro writer はゲート無しで登録直後の
        // ブロックから書き始めるため、登録が再生開始より遅れるとファイル先頭は playStart より
        // 後ろになる。旧実装は「ファイル先頭 = playStart」仮定で確定クリップを置いており、
        // その分内容が手前へずれていた (targets 側と同じ登録遅れズレの retro 版)。
        beginTest("retrospective: commit placement uses actual first-write position");
        const double blockSecs = (double)kBlock / kSR;

        Scene s;
        s.start();

        RecordingManager mgr(s.engine, *s.tm, s.fmt);
        auto recDir = tempDir.getChildFile("retro_firstwrite");
        mgr.getAudioFolder = [recDir] { return recDir; };

        auto* track = s.tm->addTrack({}, false);

        // 再生を先に回してから遡及キャプチャ登録 (登録遅れ 3 ブロックを模擬)
        const int lateBlocks = 3;
        s.engine.setPosition(1.0);
        s.engine.play();
        runBlocksWithInput(s.engine, lateBlocks, 0.25f);
        expect(mgr.startRetrospective(track, 1.0), "retro capture starts");
        runBlocksWithInput(s.engine, 40, 0.25f);

        const double expFileStart = 1.0 + lateBlocks * blockSecs;
        expectWithinAbsoluteError(s.engine.getRecordingFeed().getRetroFirstWritePos(0.0), expFileStart,
                                  blockSecs * 1.5);

        const double endPos = s.engine.getCurrentPositionSeconds();
        mgr.stopRetrospective(true, endPos);   // Cmd+Shift+R の確定
        s.engine.stop();

        // クリップ左端 = 実ファイル先頭 / fileOffset 0 / 尺 = 実書き込み分
        auto* lane0 = track->getLane(0);
        expect(lane0 != nullptr && lane0->clips.size() == 1, "retro commit placed one clip");
        if (lane0 != nullptr && !lane0->clips.empty())
        {
            auto* c = lane0->clips.front().get();
            expectWithinAbsoluteError(c->getStartPosition(), expFileStart, blockSecs * 1.5);
            expectWithinAbsoluteError(c->getFileOffset(), 0.0, 1e-6);
            expectWithinAbsoluteError(c->getDuration(), endPos - expFileStart, blockSecs * 1.5);
        }

        // マーカーは解除では消えず (停止処理が配置で読むため)、次の登録でリセットされる
        expect(s.engine.getRecordingFeed().getRetroFirstWritePos(-1.0) >= 0.0, "marker retained after teardown");
        expect(mgr.startRetrospective(track, 2.0), "second retro capture starts");
        expectWithinAbsoluteError(s.engine.getRecordingFeed().getRetroFirstWritePos(123.0), 123.0, 1e-9);
        mgr.stopRetrospective(false, 2.0);   // 破棄 (後始末)
    }

    void testStereoWriterMonoInput()
    {
        // 回帰テスト: ステレオ arm したトラック (2ch writer / tgt.stereo=true) を
        // モノ入力デバイス (numInputChannels==1) で録音すると、旧コードは
        // 「tgt.stereo && numInputChannels>=2」が false になり else 分岐で 1 要素配列を
        // 2ch ThreadedWriter に渡していた → Buffer::write が data[1] を境界外参照して
        // クラッシュ (Mac SIGSEGV / Win AV・v0.5.6 から継続していた録音データ損失バグ)。
        // 修正で stereo 分岐は入力が 1ch でも常に 2 要素配列 (L を複製) を渡す。
        beginTest("recording: stereo writer with mono input does not crash (OOB write)");

        Scene s;
        s.start();

        juce::TimeSliceThread bg("StereoMonoTestThread");
        bg.startThread();
        auto wav = tempDir.getChildFile("stereo_mono.wav");
        std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> tw;
        {
            juce::WavAudioFormat waf;
            using SF = juce::AudioFormatWriterOptions::SampleFormat;
            auto wopts = juce::AudioFormatWriterOptions{}
                             .withSampleRate(kSR).withNumChannels(2)   // ステレオ writer
                             .withBitsPerSample(32).withSampleFormat(SF::floatingPoint);
            wav.deleteFile();
            auto fos = std::make_unique<juce::FileOutputStream>(wav);
            expect(fos->openedOk(), "writer stream open");
            std::unique_ptr<juce::OutputStream> os = std::move(fos);
            std::unique_ptr<juce::AudioFormatWriter> w(waf.createWriterFor(os, wopts));
            expect(w != nullptr, "writer create");
            tw = std::make_unique<juce::AudioFormatWriter::ThreadedWriter>(w.release(), bg, 65536);
        }
        // stereo=true で登録するが、駆動は 1 入力チャンネルのみ (runBlocksWithInput)
        s.engine.getRecordingFeed().setTargets({ { tw.get(), nullptr, 0, /*stereo=*/true } });

        s.engine.getRecordingFeed().setActive(true, 0.0, 0.0);
        s.engine.setPosition(0.0);
        s.engine.play();
        runBlocksWithInput(s.engine, 40, 0.25f);   // ここで旧コードは境界外参照でクラッシュ
        s.engine.stop();
        s.engine.getRecordingFeed().setActive(false);

        expect(s.engine.getRecordingFeed().getSampleCount() > 0, "stereo writer received samples from mono input");

        s.engine.getRecordingFeed().setTargets({});
        tw.reset();
        bg.stopThread(2000);
        expect(wav.existsAsFile() && wav.getSize() > 0, "stereo/mono recorded file has data");
    }

    std::vector<float> renderLeft(AudioEngine& e, int blocks)
    {
        std::vector<float> r;
        juce::AudioBuffer<float> out(2, kBlock);
        for (int i = 0; i < blocks; ++i)
        {
            out.clear();
            float* c[2] = { out.getWritePointer(0), out.getWritePointer(1) };
            e.audioDeviceIOCallbackWithContext(nullptr, 0, c, 2, kBlock, {});
            r.insert(r.end(), c[0], c[0] + kBlock);
        }
        return r;
    }

    Track* addMidiNote(Scene& s, bool synth, double start, double end)
    {
        auto* t = s.tm->addTrack({}, false);
        t->setMidiTrack(true);
        t->setSynthEnabled(synth);
        t->setVolume(0.0f); t->setPan(0.0f);
        auto* c = t->addMidiClip(0.0, 8.0);
        auto on = juce::MidiMessage::noteOn(1, 69, (juce::uint8) 127);  on.setTimeStamp(start);
        auto off = juce::MidiMessage::noteOff(1, 69);                   off.setTimeStamp(end);
        c->getSequence().addEvent(on);
        c->getSequence().addEvent(off);
        c->getSequence().updateMatchedPairs();
        if (! synth) t->getPluginChain().addPlugin(std::make_unique<MidiTriggeredFakePlugin>());
        return t;
    }

    void testLoopIsSampleExact()
    {
        beginTest("loop: wraps at the exact sample (nothing past the end, nothing missing at the head)");
        const int len = 240000;
        juce::AudioBuffer<float> b(1, len);
        for (int i = 0; i < len; ++i) b.setSample(0, i, (float) (i + 1) / 1048576.0f);
        auto wav = tempDir.getChildFile("loop_ramp.wav");
        wav.deleteFile();
        {
            std::unique_ptr<juce::OutputStream> os = wav.createOutputStream();
            using SF = juce::AudioFormatWriterOptions::SampleFormat;
            auto w = juce::WavAudioFormat().createWriterFor(os, juce::AudioFormatWriterOptions{}
                .withSampleRate(kSR).withNumChannels(1).withBitsPerSample(32).withSampleFormat(SF::floatingPoint));
            expect(w != nullptr && w->writeFromAudioSampleBuffer(b, 0, len), "ramp source");
        }
        const int ls = 24000, le = 48100, declick = 64;   // ブロック長 (512) の倍数ではない長さ
        Scene s;
        s.addConstTrack(wav, 5.0);
        s.start();
        s.engine.setLoopRange(ls / kSR, le / kSR, true);
        s.engine.setPosition(40000 / kSR);
        s.engine.play();
        const auto r = renderLeft(s.engine, 150);

        int bad = 0, wraps = 0, pos = 40000, sinceWrap = 1 << 20;
        for (size_t i = 0; i < r.size(); ++i)
        {
            const int v = juce::roundToInt(r[i] * 1048576.0f);
            if (i >= 1024 && sinceWrap >= declick && v != pos + 1) ++bad;   // 再生開始直後の繋ぎは除く
            ++sinceWrap;
            if (++pos == le) { pos = ls; ++wraps; sinceWrap = 0; }
        }
        expect(wraps >= 2, "wrapped more than once");
        expectEquals(bad, 0, "every sample is where it should be");

        beginTest("loop: a MIDI note and a click right at the loop head sound on every pass");
        for (bool synth : { true, false })
        {
            Scene m;
            addMidiNote(m, synth, 0.5, 0.7);
            m.start();
            m.engine.setLoopRange(0.5, 1.0, true);
            m.engine.setPosition(0.9);
            m.engine.play();
            runBlocks(m.engine, 10);              // 0.1 秒 = 折り返した直後
            for (int pass = 0; pass < 3; ++pass)
            {
                float p = 0.0f;
                runBlocks(m.engine, 12, &p);      // 先頭から 0.13 秒以内
                expect(p > 0.2f, "note at the loop head sounds, pass " + juce::String(pass));
                runBlocks(m.engine, 35);          // 合計 47 ブロック ≒ 0.5 秒で 1 周
            }
        }
        {
            Scene c;
            c.tm->addClickTrack();
            c.start();
            c.engine.getMetronome().setBpm(120.0);      // 1 拍 0.5 秒
            c.engine.getMetronome().setEnabled(true);
            c.engine.setLoopRange(0.5, 1.0, true);   // 1 拍だけのループ
            c.engine.setPosition(0.75);
            c.engine.play();
            float p = 0.0f;
            runBlocks(c.engine, 10, &p);
            expect(p < 1.0e-4f, "no click when starting in the middle of a beat");
            for (int pass = 0; pass < 3; ++pass)
            {
                runBlocks(c.engine, 16, &p);
                expect(p > 0.05f, "click on the loop head, pass " + juce::String(pass));
                runBlocks(c.engine, 31);
            }
        }
    }

    // 再生中のテイク採用/録音の確定でクリップが覆われて消える時、音声処理が読み終えるまで破棄しない
    // (旧実装はその場で破棄しており、ASan が heap-use-after-free を検出した)
    void testClipsCoveredWhilePlaying()
    {
        beginTest("clips covered by a new recording while playing are kept until the audio thread lets go");
        auto wav = tempDir.getChildFile("covered.wav");
        expect(writeMonoConstWav(wav, (int) (kSR * 6.0), 0.5f), "write wav");
        Scene s;
        auto* t = s.addConstTrack(wav, 4.0);
        s.start(); s.engine.play();
        runBlocks(s.engine, 20);

        auto* nc = t->getLane(0)->addClip(wav, 0.0, 5.0, t->getFormatManager(), t->getThumbnailCache());
        std::vector<std::unique_ptr<AudioClip>> removed;
        t->trimAndCrossfadeOnLane0(nc, 0.0, 5.0, &removed);
        expectEquals((int) removed.size(), 1, "the covered clip is handed over, not destroyed");
        s.engine.deferClipDestruction(std::move(removed));
        float p = 0.0f;
        runBlocks(s.engine, 5, &p);
        expectWithinAbsoluteError(p, 0.5f, 0.01f, "the old clip keeps sounding until the rebuild");
        s.engine.invalidatePlayback();
        runBlocks(s.engine, 10, &p);
        expectWithinAbsoluteError(p, 0.5f, 0.01f, "the new clip takes over");
    }

    void testGainEnvelopeEditedWhilePlaying()
    {
        beginTest("gain envelope edited while playing is published as a copy");
        auto wav = tempDir.getChildFile("env.wav");
        expect(writeMonoConstWav(wav, (int) (kSR * 6.0), 0.5f), "write wav");
        Scene s;
        auto* t = s.addConstTrack(wav, 5.0);
        s.start(); s.engine.play();
        float p = 0.0f;
        runBlocks(s.engine, 10, &p);
        expectWithinAbsoluteError(p, 0.5f, 0.01f, "no envelope yet");

        auto& pts = t->getLane(0)->clips.front()->getGainPointsRW();
        for (int i = 0; i < 100; ++i) pts.push_back({ i * 0.05, -20.0f });
        runBlocks(s.engine, 2, &p);
        expectWithinAbsoluteError(p, 0.5f, 0.01f, "edits are not read directly");
        s.engine.refreshGainEnvelopes();
        runBlocks(s.engine, 2);
        runBlocks(s.engine, 2, &p);
        expectWithinAbsoluteError(p, 0.05f, 0.005f, "published");
        pts.clear();
        s.engine.refreshGainEnvelopes();
        runBlocks(s.engine, 2);
        runBlocks(s.engine, 2, &p);
        expectWithinAbsoluteError(p, 0.5f, 0.01f, "cleared");
    }

    void testMidiNotesDoNotHang()
    {
        beginTest("MIDI: notes do not hang after mute, stop or seek");
        for (bool synth : { true, false })
        {
            const juce::String who = synth ? "synth: " : "plug-in: ";
            float p = 0.0f;
            {
                Scene s;
                auto* t = addMidiNote(s, synth, 0.1, 0.5);
                s.start(); s.engine.play();
                runBlocks(s.engine, 20, &p);
                expect(p > 0.2f, who + "sounds");
                t->setMuted(true);
                runBlocks(s.engine, 5);
                runBlocks(s.engine, 5, &p);
                expect(p < 0.01f, who + "silent while muted");
                runBlocks(s.engine, 50);          // ミュート中にノートが終わる
                t->setMuted(false);
                runBlocks(s.engine, 20, &p);
                expect(p < 0.01f, who + "silent after unmuting");
            }
            {
                Scene s;
                addMidiNote(s, synth, 0.1, 4.0);
                s.start(); s.engine.play();
                runBlocks(s.engine, 20);
                s.engine.stop();
                runBlocks(s.engine, 20);
                s.engine.setPosition(5.0);
                s.engine.play();
                runBlocks(s.engine, 20);
                runBlocks(s.engine, 5, &p);
                expect(p < 0.01f, who + "silent when played elsewhere after a stop");
            }
            {
                Scene s;
                addMidiNote(s, synth, 0.1, 4.0);
                s.start(); s.engine.play();
                runBlocks(s.engine, 20);
                s.engine.setPosition(5.0);
                runBlocks(s.engine, 20);
                runBlocks(s.engine, 5, &p);
                expect(p < 0.01f, who + "silent after a seek");
            }
            {
                Scene s;                          // キーボードの演奏先でも、停止したら鳴り止む
                addMidiNote(s, synth, 0.1, 4.0);
                s.start();
                s.engine.getLiveMidi().setTarget(0);
                s.engine.play();
                runBlocks(s.engine, 20);
                s.engine.stop();
                runBlocks(s.engine, 20);
                runBlocks(s.engine, 5, &p);
                expect(p < 0.01f, who + "live target is silent after a stop");
            }
            {
                Scene s;                          // 長さの変わるブロックをシークと誤認して音を切らない
                addMidiNote(s, synth, 0.1, 4.0);
                s.start(); s.engine.play();
                juce::AudioBuffer<float> out(2, kBlock);
                float lowest = 1.0f;
                for (int i = 0; i < 80; ++i)
                {
                    out.clear();
                    const int n = (i % 2) ? 100 : kBlock;
                    float* c[2] = { out.getWritePointer(0), out.getWritePointer(1) };
                    s.engine.audioDeviceIOCallbackWithContext(nullptr, 0, c, 2, n, {});
                    if (i > 40) lowest = juce::jmin(lowest, out.getMagnitude(0, 0, n));
                }
                expect(lowest > 0.15f, who + "keeps sounding with varying block sizes");
            }
        }
    }

    void testLoopWrapFromOutside()
    {
        beginTest("loop: starting past loopEnd plays forward (no yank into loop)");
        // 回帰テスト: ルーラーでループ範囲を設定し、再生バーがループ末尾より後ろにある状態で
        // 再生すると、最初のブロックで newPos >= loopEnd が成立して fmod でループ範囲内へ
        // 引き戻されていた (再生位置が全然違う所から鳴るバグ)。ラップは「末尾を下から跨いだ」
        // 時だけにする修正の担保。位置の前進だけ見ればよいのでクリップは無しでよい。
        const double blockSecs = (double)kBlock / kSR;
        const double ls = 0.3, le = 0.8;

        // ── A: ループ末尾より後ろ (1.2) から再生 → ループ内へ引き戻されず前進する ──
        {
            Scene s;
            s.start();
            s.engine.setLoopRange(ls, le, true);
            const double startPos = 1.2;          // loopEnd(0.8) より後ろ
            s.engine.setPosition(startPos);
            s.engine.play();
            const int blocks = 20;                // ~0.21s
            runBlocks(s.engine, blocks);
            const double pos = s.engine.getCurrentPositionSeconds();
            // 引き戻されていれば pos は [0.3, 0.8) に入る。修正後は startPos から前進し続ける。
            const double expected = startPos + blocks * blockSecs;
            expectWithinAbsoluteError(pos, expected, 2.0 * blockSecs);
            expect(pos > le, "position stays past loopEnd (not wrapped into the loop)");
        }

        // ── B: ループ内 (末尾手前) から再生 → 末尾を跨いだら正しくラップする (通常動作不変) ──
        {
            Scene s;
            s.start();
            s.engine.setLoopRange(ls, le, true);
            const double startPos = 0.78;         // loopEnd(0.8) の手前 = 跨いでラップするはず
            s.engine.setPosition(startPos);
            s.engine.play();
            const int blocks = 20;                // 末尾を 1 回以上跨ぐのに十分
            runBlocks(s.engine, blocks);
            const double pos = s.engine.getCurrentPositionSeconds();
            expect(pos >= ls && pos < le, "position wrapped back inside [loopStart, loopEnd)");
            expect(pos < startPos, "position is behind the start (proves it wrapped)");
        }
    }

    // 入力モニターの返しがトラックの INS チェーンを尊重すること (Phase A の回帰テスト)。
    // ゲイン×2 のスタブプラグインで「信号がチェーンを通ったか」を出力ピークで判定する。
    void testMonitorThroughInserts()
    {
        beginTest("input monitoring honours the track INS chain (FX on the live return)");

        // 入力 const を流して全ブロックの L ピークを返すローカルヘルパ (停止 / 再生どちらでも)。
        auto runWithInput = [](AudioEngine& eng, int n, float inVal) -> float
        {
            juce::AudioBuffer<float> out(2, kBlock), in(1, kBlock);
            juce::FloatVectorOperations::fill(in.getWritePointer(0), inVal, kBlock);
            const float* ins[1] = { in.getReadPointer(0) };
            float peak = 0.0f;
            for (int i = 0; i < n; ++i)
            {
                out.clear();
                float* chans[2] = { out.getWritePointer(0), out.getWritePointer(1) };
                eng.audioDeviceIOCallbackWithContext(ins, 1, chans, 2, kBlock, {});
                peak = juce::jmax(peak, out.getMagnitude(0, 0, kBlock));
            }
            return peak;
        };

        // ── (1) ドライモニタ: チェーン未設定なら入力がそのまま返る (~0.25) ──
        {
            Scene s;
            auto* t = s.tm->addTrack({}, false);   // 空トラック (クリップ無し)
            t->setVolume(0.0f); t->setPan(0.0f);
            s.start();                              // 停止中 (play しない)
            s.engine.getMonitor().setActive(true);
            s.engine.getMonitor().setReverbSend(0.0f);
            s.engine.setMonitorChain(nullptr, t->getInputChannel(), t->isStereo(), t->getPan(), t->getVolume());
            const float peak = runWithInput(s.engine, 4, 0.25f);
            expect(std::abs(peak - 0.25f) < 0.01f, "dry monitor returns input unchanged (~0.25)");
        }

        // ── (2) FX モニタ: ゲイン×2 を通すと返しが ~0.5 になる ──
        {
            Scene s;
            auto* t = s.tm->addTrack({}, false);
            t->setVolume(0.0f); t->setPan(0.0f);
            t->getPluginChain().addPlugin(std::make_unique<GainFakePlugin>(2.0f));
            s.start();
            s.engine.getMonitor().setActive(true);
            s.engine.getMonitor().setReverbSend(0.0f);
            s.engine.setMonitorChain(&t->getPluginChain(), t->getInputChannel(), t->isStereo(), t->getPan(), t->getVolume());
            const float peak = runWithInput(s.engine, 4, 0.25f);
            expect(std::abs(peak - 0.5f) < 0.01f, "INS (gain x2) is applied to the monitor return (~0.5)");

            // ループの折り返しではブロックが途中で分かれる。その後も INS を通し続ける
            s.engine.setLoopRange(0.0, (kBlock * 3 + 100) / kSR, true);
            s.engine.setPosition(0.0);
            s.engine.play();
            bool always = true;
            for (int i = 0; i < 20; ++i) always = always && std::abs(runWithInput(s.engine, 1, 0.25f) - 0.5f) < 0.01f;
            expect(always, "the INS stays on the monitor return after the loop wraps");
        }

        // ── (3) 逃げ道: プラグインがあっても setMonitorChain(nullptr) ならドライに戻る ──
        // (環境設定 monitorThroughInserts=false 相当の経路)
        {
            Scene s;
            auto* t = s.tm->addTrack({}, false);
            t->setVolume(0.0f); t->setPan(0.0f);
            t->getPluginChain().addPlugin(std::make_unique<GainFakePlugin>(2.0f));
            s.start();
            s.engine.getMonitor().setActive(true);
            s.engine.getMonitor().setReverbSend(0.0f);
            s.engine.setMonitorChain(nullptr, t->getInputChannel(), t->isStereo(), t->getPan(), t->getVolume());
            const float peak = runWithInput(s.engine, 4, 0.25f);
            expect(std::abs(peak - 0.25f) < 0.01f,
                   "monitor chain off: dry return even with a plugin present (~0.25)");
        }

        // ── (4) 二重処理ガード: 再生中、モニタ対象トラックのクリップはチェーンを通さない ──
        // クリップ 0.25 + ゲイン×2。4a: モニタ OFF → 再生がチェーンを通り 0.5。
        // 4b: モニタ ON (対象=このトラック) + 入力無音 → クリップはチェーンを通らず dry 0.25
        // (ガードが無いと再生で 1 回 + モニタで 1 回 = 同一インスタンス二重処理になる)。
        {
            auto wav = tempDir.getChildFile("mon_clip.wav");
            expect(writeMonoConstWav(wav, (int)kSR, 0.25f), "source write");

            // 4a: モニタ OFF → 再生クリップにチェーンが掛かる
            {
                Scene s;
                auto* t = s.addConstTrack(wav, 1.0);
                t->getPluginChain().addPlugin(std::make_unique<GainFakePlugin>(2.0f));
                s.start();
                s.engine.play();
                float pl = 0, pr = 0;
                runBlocks(s.engine, 10, &pl, &pr);
                expect(std::abs(pl - 0.5f) < 0.01f, "monitor off: clip plays through the chain (x2 ~0.5)");
            }

            // 4b: モニタ ON (対象トラック) + 入力無音 → クリップはチェーンを通らず dry
            {
                Scene s;
                auto* t = s.addConstTrack(wav, 1.0);
                t->getPluginChain().addPlugin(std::make_unique<GainFakePlugin>(2.0f));
                s.start();
                s.engine.getMonitor().setActive(true);
                s.engine.getMonitor().setReverbSend(0.0f);
                s.engine.setMonitorChain(&t->getPluginChain(), t->getInputChannel(), t->isStereo(), t->getPan(), t->getVolume());
                s.engine.play();
                const float peak = runWithInput(s.engine, 12, 0.0f);
                expect(std::abs(peak - 0.25f) < 0.01f,
                       "monitor target: clip bypasses the chain during playback (no double-process ~0.25)");
            }
        }

        // ── (4c) 書き出し中はモニタ返しが休止する (offlineRenderActive ガード・案 a) ──
        // 書き出しスレッドとモニタ経路が同一プラグインインスタンスを交互に processBlock して
        // 書き出しを破損させないため、書き出し中は返しを丸ごと止める。解除で復帰する。
        {
            Scene s;
            auto* t = s.tm->addTrack({}, false);
            t->setVolume(0.0f); t->setPan(0.0f);
            t->getPluginChain().addPlugin(std::make_unique<GainFakePlugin>(2.0f));
            s.start();
            s.engine.getMonitor().setActive(true);
            s.engine.getMonitor().setReverbSend(0.0f);
            s.engine.setMonitorChain(&t->getPluginChain(), t->getInputChannel(), t->isStereo(), t->getPan(), t->getVolume());

            s.engine.setOfflineRenderActiveForTests(true);
            const float pOff = runWithInput(s.engine, 4, 0.25f);
            expect(pOff < 0.001f, "monitor return is muted while an offline render is active");

            s.engine.setOfflineRenderActiveForTests(false);
            const float pOn = runWithInput(s.engine, 4, 0.25f);
            expect(std::abs(pOn - 0.5f) < 0.01f,
                   "monitor return resumes (through the chain) after the render flag clears (~0.5)");
        }

        // ── (4d) 直前まで返していた声の残響が、書き出したファイルの頭に混ざらない ──
        {
            Scene s;
            auto wav = tempDir.getChildFile("monitor_tail.wav");
            expect(writeMonoConstWav(wav, (int) kSR, 0.25f), "source write");
            auto* t = s.tm->addTrack({}, false);
            auto* c = t->addClip(wav, 1.0, 0.5);
            c->setFadeInSecs(0.0); c->setFadeOutSecs(0.0);
            t->setVolume(0.0f); t->setPan(0.0f);
            t->getPluginChain().addPlugin(BuiltInFactory::create("utawave.reverb"));
            s.start();
            s.engine.getMonitor().setActive(true);
            s.engine.setMonitorChain(&t->getPluginChain(), t->getInputChannel(), t->isStereo(), t->getPan(), t->getVolume());
            expect(runWithInput(s.engine, 40, 0.5f) > 0.1f, "the voice is returned through the reverb");
            juce::AudioBuffer<float> out;
            s.engine.renderOfflineRange(0.0, 1.5, out, {}, {}, false, true);
            expect(out.getMagnitude(0, 0, (int) (kSR * 0.9)) < 1.0e-6f, "silent before the clip starts");
            expect(out.getMagnitude(0, (int) (kSR * 1.1), 1000) > 0.05f, "the clip is there");
            expect(! t->getPluginChain().getPlugin(0)->isNonRealtime(), "back to real time after the export");
            expect(runWithInput(s.engine, 4, 0.5f) > 0.1f, "the return works again after the export");
        }

        // ── (5) mono 入力の返しはセンター (L=R) になる (L/R 分離バグの回帰テスト) ──
        // 2ch デバイスで ch0=0.3 / ch1=0.7 を与え、mono トラックを inputCh=0 でモニタする。
        // 旧実装は device ch0→L / ch1→R 固定で L=0.3 / R=0.7 と分離した。修正後は選択 ch(0) を
        // L/R 両方へ返すので L=R=0.3 (センター)。
        {
            Scene s;
            auto* t = s.tm->addTrack({}, false);     // mono
            t->setVolume(0.0f); t->setPan(0.0f);
            t->setInputChannel(0);
            s.start();
            s.engine.getMonitor().setActive(true);
            s.engine.getMonitor().setReverbSend(0.0f);
            s.engine.setMonitorChain(nullptr, t->getInputChannel(), t->isStereo(), t->getPan(), t->getVolume());

            juce::AudioBuffer<float> out(2, kBlock), in(2, kBlock);
            juce::FloatVectorOperations::fill(in.getWritePointer(0), 0.3f, kBlock);
            juce::FloatVectorOperations::fill(in.getWritePointer(1), 0.7f, kBlock);
            const float* ins[2] = { in.getReadPointer(0), in.getReadPointer(1) };
            float pL = 0.0f, pR = 0.0f;
            for (int i = 0; i < 4; ++i)
            {
                out.clear();
                float* chans[2] = { out.getWritePointer(0), out.getWritePointer(1) };
                s.engine.audioDeviceIOCallbackWithContext(ins, 2, chans, 2, kBlock, {});
                pL = juce::jmax(pL, out.getMagnitude(0, 0, kBlock));
                pR = juce::jmax(pR, out.getMagnitude(1, 0, kBlock));
            }
            expect(std::abs(pL - 0.3f) < 0.01f, "mono monitor: L = selected input ch (~0.3)");
            expect(std::abs(pR - 0.3f) < 0.01f, "mono monitor: R = same selected ch, centered (~0.3, not 0.7)");
        }

        // ── (6) stereo 入力の返しは inputCh→L / inputCh+1→R ──
        {
            Scene s;
            auto* t = s.tm->addTrack({}, true);      // stereo
            t->setVolume(0.0f); t->setPan(0.0f);
            t->setInputChannel(0);
            s.start();
            s.engine.getMonitor().setActive(true);
            s.engine.getMonitor().setReverbSend(0.0f);
            s.engine.setMonitorChain(nullptr, t->getInputChannel(), t->isStereo(), t->getPan(), t->getVolume());

            juce::AudioBuffer<float> out(2, kBlock), in(2, kBlock);
            juce::FloatVectorOperations::fill(in.getWritePointer(0), 0.3f, kBlock);
            juce::FloatVectorOperations::fill(in.getWritePointer(1), 0.7f, kBlock);
            const float* ins[2] = { in.getReadPointer(0), in.getReadPointer(1) };
            float pL = 0.0f, pR = 0.0f;
            for (int i = 0; i < 4; ++i)
            {
                out.clear();
                float* chans[2] = { out.getWritePointer(0), out.getWritePointer(1) };
                s.engine.audioDeviceIOCallbackWithContext(ins, 2, chans, 2, kBlock, {});
                pL = juce::jmax(pL, out.getMagnitude(0, 0, kBlock));
                pR = juce::jmax(pR, out.getMagnitude(1, 0, kBlock));
            }
            expect(std::abs(pL - 0.3f) < 0.01f, "stereo monitor: L = inputCh (~0.3)");
            expect(std::abs(pR - 0.7f) < 0.01f, "stereo monitor: R = inputCh+1 (~0.7)");
        }

        // ── (7) パンが返しに反映される (mono, ハードL / ハードR) ──
        // mono 入力 0.3 を pan=-1 (左) でモニタ → L=0.3 / R=0、pan=+1 (右) → L=0 / R=0.3。
        auto runPanned = [](Scene& s, float pan, float* pL, float* pR)
        {
            auto* t = s.tm->getTrack(0);
            t->setPan(pan);
            s.engine.setMonitorChain(nullptr, t->getInputChannel(), t->isStereo(), t->getPan(), t->getVolume());
            juce::AudioBuffer<float> out(2, kBlock), in(1, kBlock);
            juce::FloatVectorOperations::fill(in.getWritePointer(0), 0.3f, kBlock);
            const float* ins[1] = { in.getReadPointer(0) };
            *pL = *pR = 0.0f;
            for (int i = 0; i < 4; ++i)
            {
                out.clear();
                float* chans[2] = { out.getWritePointer(0), out.getWritePointer(1) };
                s.engine.audioDeviceIOCallbackWithContext(ins, 1, chans, 2, kBlock, {});
                *pL = juce::jmax(*pL, out.getMagnitude(0, 0, kBlock));
                *pR = juce::jmax(*pR, out.getMagnitude(1, 0, kBlock));
            }
        };
        {
            Scene s;
            auto* t = s.tm->addTrack({}, false);     // mono
            t->setVolume(0.0f); t->setInputChannel(0);
            s.start();
            s.engine.getMonitor().setActive(true);
            s.engine.getMonitor().setReverbSend(0.0f);

            float pL = 0, pR = 0;
            runPanned(s, -1.0f, &pL, &pR);           // ハードL
            expect(std::abs(pL - 0.3f) < 0.01f, "pan hard L: monitor L = input (~0.3)");
            expect(pR < 0.01f,                   "pan hard L: monitor R silent (~0)");

            runPanned(s, +1.0f, &pL, &pR);           // ハードR
            expect(pL < 0.01f,                   "pan hard R: monitor L silent (~0)");
            expect(std::abs(pR - 0.3f) < 0.01f, "pan hard R: monitor R = input (~0.3)");
        }

        // ── (8) フェーダー音量が返しに反映される (mono, -6dB ≒ ゲイン 0.5) ──
        // mono 入力 0.4 を -6.02dB のトラックでモニタ → 返しは ~0.2 (= 0.4 * 0.5)。
        // 0dB (gain 1.0) は従来どおり素通り (~0.4)。
        {
            Scene s;
            auto* t = s.tm->addTrack({}, false);     // mono
            t->setPan(0.0f); t->setInputChannel(0);
            s.start();
            s.engine.getMonitor().setActive(true);
            s.engine.getMonitor().setReverbSend(0.0f);

            auto monitorPeak = [&s](Track* tr) -> float
            {
                s.engine.setMonitorChain(nullptr, tr->getInputChannel(), tr->isStereo(),
                                         tr->getPan(), tr->getVolume());
                juce::AudioBuffer<float> out(2, kBlock), in(1, kBlock);
                juce::FloatVectorOperations::fill(in.getWritePointer(0), 0.4f, kBlock);
                const float* ins[1] = { in.getReadPointer(0) };
                float peak = 0.0f;
                for (int i = 0; i < 4; ++i)
                {
                    out.clear();
                    float* chans[2] = { out.getWritePointer(0), out.getWritePointer(1) };
                    s.engine.audioDeviceIOCallbackWithContext(ins, 1, chans, 2, kBlock, {});
                    peak = juce::jmax(peak, out.getMagnitude(0, 0, kBlock));
                }
                return peak;
            };

            t->setVolume(0.0f);
            expect(std::abs(monitorPeak(t) - 0.4f) < 0.01f, "fader 0dB: monitor return unchanged (~0.4)");

            t->setVolume(-6.0206f);                  // gain ~0.5
            expect(std::abs(monitorPeak(t) - 0.2f) < 0.01f, "fader -6dB: monitor return halved (~0.2)");
        }

        // ── (9) setMonitorChain は未 prepare のチェーンを prepare する ──
        // 停止中に追加したトラック等、preparePlayback を経ていないチェーンに挿したプラグインが
        // モニター返しで効くことの保証 (UI 側で onChainChanged → sync → setMonitorChain を呼ぶ前提)。
        // PrepareGatedFakePlugin は prepareToPlay されないとゲインを掛けない。
        {
            Scene s;
            s.start();                               // device 開始 (この時点で tm にトラックは無い)
            auto* t = s.tm->addTrack({}, false);     // start 後に追加 = チェーンは未 prepare
            t->setVolume(0.0f); t->setPan(0.0f); t->setInputChannel(0);
            t->getPluginChain().addPlugin(std::make_unique<PrepareGatedFakePlugin>(2.0f));

            s.engine.getMonitor().setActive(true);
            s.engine.getMonitor().setReverbSend(0.0f);
            // setMonitorChain が未 prepare を検出して prepareToPlay する → ゲインが効く
            s.engine.setMonitorChain(&t->getPluginChain(), t->getInputChannel(), t->isStereo(),
                                     t->getPan(), t->getVolume());
            const float peak = runWithInput(s.engine, 4, 0.25f);
            expect(std::abs(peak - 0.5f) < 0.01f,
                   "setMonitorChain prepares an unprepared chain so the plugin works (~0.5)");
        }
    }

    // 停止中もトラックのプラグインチェーンを処理し、プラグインが自前生成する音 (Melodyne の編集
    // プレビュー等) が出力へ乗ることを検証する。GeneratorFakePlugin は入力に関係なく定数を出す。
    void testStoppedPluginPreview()
    {
        beginTest("stopped: track plugin chain is processed so it can output preview audio (Melodyne-style)");

        auto wav = tempDir.getChildFile("stopprev_clip.wav");
        expect(writeMonoConstWav(wav, (int) kSR, 0.0f), "silent clip source");  // クリップ自体は無音でよい

        // 停止中 (play しない) に n ブロック駆動し L ピークを返す。入力 nullptr = モニタ非干渉。
        auto stoppedPeak = [](AudioEngine& eng, int n) -> float
        {
            juce::AudioBuffer<float> out(2, kBlock);
            float peak = 0.0f;
            for (int i = 0; i < n; ++i)
            {
                out.clear();
                float* chans[2] = { out.getWritePointer(0), out.getWritePointer(1) };
                eng.audioDeviceIOCallbackWithContext(nullptr, 0, chans, 2, kBlock, {});
                peak = juce::jmax(peak, out.getMagnitude(0, 0, kBlock));
            }
            return peak;
        };

        // (1) プラグイン付きトラック: 停止中でもチェーンが処理され、生成音 (0.5) が出力に乗る
        {
            Scene s;
            auto* t = s.addConstTrack(wav, 1.0);     // クリップ有 = clipTracks に載る
            t->getPluginChain().addPlugin(std::make_unique<GeneratorFakePlugin>(0.5f));
            s.start();                               // 停止中
            const float peak = stoppedPeak(s.engine, 4);
            expect(std::abs(peak - 0.5f) < 0.02f,
                   "stopped: plugin-generated preview reaches output (~0.5)");
        }

        // (2) プラグイン無しトラック: 停止中はチェーンを処理しない → 無音 (クリップも鳴らさない)
        {
            Scene s;
            s.addConstTrack(wav, 1.0);               // プラグイン無し
            s.start();
            expect(stoppedPeak(s.engine, 4) < 1.0e-4f,
                   "stopped: no plugin => silent (clips are not played when stopped)");
        }

        // (3) ミュートしたプラグイン付きトラック: 停止中もプレビューしない → 無音
        {
            Scene s;
            auto* t = s.addConstTrack(wav, 1.0);
            t->getPluginChain().addPlugin(std::make_unique<GeneratorFakePlugin>(0.5f));
            t->setMuted(true);
            s.start();
            expect(stoppedPeak(s.engine, 4) < 1.0e-4f, "stopped: muted track => no preview");
        }
    }

    // MIDI キーボードのライブ入力 (pushLiveMidi / setLiveMidiTargetTrack)。
    // クリップ 0 個の MIDI トラックも snap->midi / synths に載る (preparePlayback の変更)、
    // 停止中は内蔵シンセ + INS チェーン (VSTi) の両方が鳴る、再生中に二重発音しない
    // (drain の直接 noteOn と mb 経由が重ならない)、ターゲット解除で鳴り止む、を固定する
    // 停止中にトラックを並べ替えた後 (停止中は再生の準備をやり直さない)、MIDI キーボードの
    // 出力先が index の古い対応で別トラックのシンセを鳴らさないこと
    void testLiveMidiTargetAfterReorder()
    {
        beginTest("live MIDI: reorder while stopped -> target re-resolves to the moved track");
        Scene s;
        auto* a = s.tm->addTrack({}, false);  a->setMidiTrack(true);  a->setSynthEnabled(true);
        auto* b = s.tm->addTrack({}, false);  b->setMidiTrack(true);  b->setSynthEnabled(false);
        for (auto* t : { a, b }) { t->setVolume(0.0f); t->setPan(0.0f); }
        s.start();

        s.tm->moveTrack(1, 0);   // b が index 0 へ (停止中: スナップショットは古いまま)
        expect(s.tm->getTrack(0) == b, "b moved to index 0");

        s.engine.ensureLiveMidiTargetPrepared(*s.tm, 0);
        s.engine.getLiveMidi().setTarget(0);
        s.engine.getLiveMidi().push(juce::MidiMessage::noteOn(1, 69, (juce::uint8) 127));
        float pL = 0, pR = 0;
        runBlocks(s.engine, 8, &pL, &pR);
        expect(pL < 0.01f, "synth-off track b at index 0 stays silent (not a's synth)");
        s.engine.getLiveMidi().push(juce::MidiMessage::noteOff(1, 69));
        runBlocks(s.engine, 30);

        s.engine.ensureLiveMidiTargetPrepared(*s.tm, 1);
        s.engine.getLiveMidi().setTarget(1);
        s.engine.getLiveMidi().push(juce::MidiMessage::noteOn(1, 69, (juce::uint8) 127));
        runBlocks(s.engine, 8, &pL, &pR);
        expectWithinAbsoluteError(pL, 0.25f, 0.03f, "track a at index 1 sounds");
    }

    // 曲の途中で上げたピッチベンド / 踏んだペダルが、頭から再生し直した時に残らない
    void testMidiStateResetOnRestart()
    {
        beginTest("MIDI restart: bend and pedal set later in the song do not leak to the start");
        struct StatePlugin : MidiTriggeredFakePlugin
        {
            int bend { 8192 }, pedal { 0 }, expression { 127 }, volume { 100 };
            void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer& midi) override
            {
                for (const auto meta : midi)
                {
                    const auto m = meta.getMessage();
                    if (m.isPitchWheel()) bend = m.getPitchWheelValue();
                    if (m.isControllerOfType(64)) pedal      = m.getControllerValue();
                    if (m.isControllerOfType(11)) expression = m.getControllerValue();
                    if (m.isControllerOfType(7))  volume     = m.getControllerValue();
                }
            }
            using MidiTriggeredFakePlugin::processBlock;
        };
        Scene s;
        auto* t = s.tm->addTrack({}, false);
        t->setMidiTrack(true);
        t->setSynthEnabled(false);
        auto* clip = t->addMidiClip(0.0, 4.0);
        auto& seq = clip->getSequence();
        seq.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8) 100), 0.0);
        seq.addEvent(juce::MidiMessage::noteOff(1, 60), 0.4);
        seq.addEvent(juce::MidiMessage::pitchWheel(1, 16000), 0.5);
        seq.addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), 0.5);
        seq.addEvent(juce::MidiMessage::controllerEvent(1, 11, 20), 0.5);
        seq.updateMatchedPairs();
        auto plugin = std::make_unique<StatePlugin>();
        auto* p = plugin.get();
        t->getPluginChain().addPlugin(std::move(plugin));
        s.start();
        s.engine.setPosition(0.0);
        s.engine.play();
        runBlocks(s.engine, (int) (0.6 * kSR / kBlock) + 1);
        expectEquals(p->bend, 16000, "bend reached the plug-in");
        expectEquals(p->pedal, 127, "pedal reached the plug-in");
        s.engine.stop();
        runBlocks(s.engine, 4);
        s.engine.setPosition(0.0);
        s.engine.play();
        runBlocks(s.engine, 2);
        expectEquals(p->bend, 8192, "bend returns to centre at the start");
        expectEquals(p->pedal, 0, "pedal is up at the start");
        expectEquals(p->expression, 127, "expression returns to full at the start");
        expectEquals(p->volume, 100, "controllers the track never uses are left alone");
        // 途中からの再生では、その位置までに指定された値のまま
        s.engine.setPosition(1.0);
        runBlocks(s.engine, 2);
        expectEquals(p->bend, 16000, "seeking past the bend restores it");
        expectEquals(p->pedal, 127, "seeking past the pedal restores it");
        s.engine.stop();
        runBlocks(s.engine, 2);
    }

    // 停止中の試聴の音は、機器が予定より短いブロックで呼んできても音程が変わらない・途切れない
    void testShortBlocksWhileStopped()
    {
        beginTest("stopped synth preview keeps its pitch when the device sends short blocks");
        Scene s;
        auto* t = s.tm->addTrack({}, false);
        t->setMidiTrack(true); t->setSynthEnabled(true); t->setSynthWaveform(0); t->setVolume(0.0f);
        s.start();
        s.engine.getLiveMidi().setTarget(0);
        s.engine.getLiveMidi().push(juce::MidiMessage::noteOn(1, 69, (juce::uint8) 127));
        runBlocks(s.engine, 8);

        std::vector<float> sound;
        juce::AudioBuffer<float> out(2, kBlock);
        for (int n : { 100, 37, 256, 1, 480 })
            for (int k = 0; k < 10; ++k)
            {
                s.engine.audioDeviceIOCallbackWithContext(nullptr, 0, out.getArrayOfWritePointers(), 2, n, {});
                sound.insert(sound.end(), out.getReadPointer(0), out.getReadPointer(0) + n);
            }
        int cycles = 0; float biggest = 0.0f;
        for (size_t i = 1; i < sound.size(); ++i)
        {
            if (sound[i - 1] < 0.0f && sound[i] >= 0.0f) ++cycles;
            biggest = juce::jmax(biggest, std::abs(sound[i] - sound[i - 1]));
        }
        expectWithinAbsoluteError((double) cycles, 440.0 * (double) sound.size() / kSR, 1.5);
        expect(biggest < 0.02f, "no jumps between blocks: " + juce::String(biggest));
    }

    void testLiveMidiInput()
    {
        beginTest("live MIDI input: empty MIDI track sounds via synth and INS chain (stopped/playing)");

        // 停止中も再生中と同じ音量 (センターは減衰なし)。内蔵シンセ 1 ボイスのフル振幅は velocity*0.25

        auto addEmptyMidiTrack = [](Scene& s, bool synthOn) -> Track*
        {
            auto* t = s.tm->addTrack({}, false);
            t->setMidiTrack(true);
            t->setSynthEnabled(synthOn);
            t->setVolume(0.0f);
            t->setPan(0.0f);
            return t;
        };

        // (1) 停止中 + 内蔵シンセ: noteOn で鳴り、noteOff のリリース (50ms) 後に無音へ。
        //     ターゲット解除 (トラック選択の切替相当) でも allNotesOff で鳴り止む
        {
            Scene s;
            auto* t = addEmptyMidiTrack(s, /*synthOn*/ true);
            s.start();
            s.engine.getLiveMidi().setTarget(0);

            s.engine.getLiveMidi().push(juce::MidiMessage::noteOn(1, 69, (juce::uint8) 127));
            float pL = 0, pR = 0;
            runBlocks(s.engine, 8, &pL, &pR);
            expectWithinAbsoluteError(pL, 0.25f, 0.03f,
                                      "stopped: synth sounds on live note-on (L)");
            expectWithinAbsoluteError(pR, 0.25f, 0.03f,
                                      "stopped: synth sounds on live note-on (R)");
            // 停止中のライブ演奏でも Peak/VU が反応する (マスター + トラック出力メータ)
            expect(s.engine.getMeters().getPeakL() > -40.0f, "stopped: master peak reacts to live playing");
            expect(s.engine.getMeters().getTrackPeakL(0) > -40.0f, "stopped: track meter reacts to live playing");

            s.engine.getLiveMidi().push(juce::MidiMessage::noteOff(1, 69));
            runBlocks(s.engine, 30);   // リリース 50ms を通過
            runBlocks(s.engine, 4, &pL, &pR);
            expect(pL < 0.01f, "stopped: silent after live note-off");

            s.engine.getLiveMidi().push(juce::MidiMessage::noteOn(1, 69, (juce::uint8) 127));
            runBlocks(s.engine, 4, &pL, &pR);
            expect(pL > 0.1f, "held note sounds before target change");
            s.engine.getLiveMidi().setTarget(-1);
            runBlocks(s.engine, 30);
            runBlocks(s.engine, 4, &pL, &pR);
            expect(pL < 0.01f, "target cleared: hanging note is stopped (allNotesOff)");

            // 押しっぱなしのまま synth を ON→OFF に切替えても note-off は落とさない
            // (ゲートは note-on のみ。落とすと停止中プレビューがボイスを鳴らし続ける)
            s.engine.getLiveMidi().setTarget(0);
            s.engine.getLiveMidi().push(juce::MidiMessage::noteOn(1, 69, (juce::uint8) 127));
            runBlocks(s.engine, 4, &pL, &pR);
            expect(pL > 0.1f, "note sounds before synth toggle");
            t->setSynthEnabled(false);
            s.engine.getLiveMidi().push(juce::MidiMessage::noteOff(1, 69));
            runBlocks(s.engine, 30);
            runBlocks(s.engine, 4, &pL, &pR);
            expect(pL < 0.01f, "note-off delivered even after synth was disabled mid-hold");
        }

        // (2) 停止中 + INS チェーン (VSTi 相当): synth OFF でもチェーンへ MIDI が届いて鳴る
        {
            Scene s;
            auto* t = addEmptyMidiTrack(s, /*synthOn*/ false);
            t->getPluginChain().addPlugin(std::make_unique<MidiTriggeredFakePlugin>());
            s.start();
            s.engine.getLiveMidi().setTarget(0);

            s.engine.getLiveMidi().push(juce::MidiMessage::noteOn(1, 60, (juce::uint8) 100));
            float pL = 0, pR = 0;
            runBlocks(s.engine, 4, &pL, &pR);
            expectWithinAbsoluteError(pL, 0.5f, 0.03f,
                                      "stopped: live MIDI reaches the INS chain (VSTi)");
            expect(s.engine.getMeters().getPeakL() > -40.0f, "stopped: master peak reacts to chain output");
            expect(s.engine.getMeters().getTrackPeakL(0) > -40.0f, "stopped: track meter reacts to chain output");

            s.engine.getLiveMidi().push(juce::MidiMessage::noteOff(1, 60));
            runBlocks(s.engine, 2);
            runBlocks(s.engine, 4, &pL, &pR);
            expect(pL < 0.01f, "stopped: chain silent after note-off");

            // ターゲット解除でチェーンの処理自体が止まる (押しっぱなしでも鳴り続けない)
            s.engine.getLiveMidi().push(juce::MidiMessage::noteOn(1, 60, (juce::uint8) 100));
            runBlocks(s.engine, 2, &pL, &pR);
            expect(pL > 0.3f, "held chain note sounds before target change");
            s.engine.getLiveMidi().setTarget(-1);
            runBlocks(s.engine, 4, &pL, &pR);
            expect(pL < 0.01f, "target cleared: chain stops rendering");

            // ターゲットを戻しても鳴り出さない: 停止中の切替時に旧チェーンへ all-notes-off
            // (liveMidiChainFlush) が届いている (旧実装は flush が再生ループ専用で、押しっぱなし
            // ノートがプラグイン内部に残り、再ターゲットで復活して鳴り続けた)
            s.engine.getLiveMidi().setTarget(0);
            runBlocks(s.engine, 4, &pL, &pR);
            expect(pL < 0.01f, "re-target: stale held note was flushed while stopped");

            // ミュート中もイベントはチェーンへ届く (出力だけ混ぜない):
            // ミュート中に離した鍵がミュート解除後に鳴り残らない
            s.engine.getLiveMidi().push(juce::MidiMessage::noteOn(1, 62, (juce::uint8) 100));
            runBlocks(s.engine, 2, &pL, &pR);
            expect(pL > 0.3f, "note sounds before mute");
            t->setMuted(true);
            runBlocks(s.engine, 2, &pL, &pR);
            expect(pL < 0.01f, "muted: chain output not mixed");
            s.engine.getLiveMidi().push(juce::MidiMessage::noteOff(1, 62));
            runBlocks(s.engine, 2);
            t->setMuted(false);
            runBlocks(s.engine, 4, &pL, &pR);
            expect(pL < 0.01f, "unmuted: note released during mute stays off");
        }

        // (3) 再生中 + 内蔵シンセ: ちょうど 1 ボイス (~0.25)。二重発音なら ~0.5 になる
        {
            Scene s;
            addEmptyMidiTrack(s, /*synthOn*/ true);
            s.start();
            s.engine.getLiveMidi().setTarget(0);
            s.engine.play();

            s.engine.getLiveMidi().push(juce::MidiMessage::noteOn(1, 69, (juce::uint8) 127));
            float pL = 0, pR = 0;
            runBlocks(s.engine, 8, &pL, &pR);
            expectWithinAbsoluteError(pL, 0.25f, 0.03f,
                                      "playing: exactly one voice (no double trigger)");
        }

        // (4) 再生中 + INS チェーン: ライブ MIDI が mb 経由でチェーンへ届く
        {
            Scene s;
            auto* t = addEmptyMidiTrack(s, /*synthOn*/ false);
            t->getPluginChain().addPlugin(std::make_unique<MidiTriggeredFakePlugin>());
            s.start();
            s.engine.getLiveMidi().setTarget(0);
            s.engine.play();

            s.engine.getLiveMidi().push(juce::MidiMessage::noteOn(1, 60, (juce::uint8) 100));
            float pL = 0, pR = 0;
            runBlocks(s.engine, 4, &pL, &pR);
            expectWithinAbsoluteError(pL, 0.5f, 0.03f,
                                      "playing: live MIDI reaches the INS chain");
        }

        // (5) 停止中に MIDI トラックを「後から」追加したケース (実バグ再現・2026-07):
        //     停止中の編集は playbackDirty を立てるだけで snapshot を再構築しないため、
        //     追加直後のトラックは activeSnapshot に synth が無く、キーボードを弾いても鳴らない。
        //     updateLiveMidiTarget から呼ぶ ensureLiveMidiTargetPrepared が synth を用意する
        {
            Scene s;
            // 最初は空 (トラック 0 個) で start → その後に MIDI トラックを追加
            s.start();
            auto* t = addEmptyMidiTrack(s, /*synthOn*/ true);
            juce::ignoreUnused(t);
            s.engine.invalidatePlayback();   // 停止中の編集: dirty を立てるだけ (再構築しない)
            s.engine.getLiveMidi().setTarget(0);

            // 修復前: この時点の snapshot には synth が無い → drain は空振りで無音のはず
            s.engine.getLiveMidi().push(juce::MidiMessage::noteOn(1, 69, (juce::uint8) 127));
            float pL = 0, pR = 0;
            runBlocks(s.engine, 8, &pL, &pR);
            expect(pL < 0.01f, "stale snapshot: newly added track has no synth yet");

            // ensureLiveMidiTargetPrepared で snapshot を再構築 → 以降は鳴る
            s.engine.getLiveMidi().push(juce::MidiMessage::noteOff(1, 69));
            runBlocks(s.engine, 4);
            s.engine.ensureLiveMidiTargetPrepared(*s.tm, 0);
            s.engine.getLiveMidi().push(juce::MidiMessage::noteOn(1, 69, (juce::uint8) 127));
            runBlocks(s.engine, 8, &pL, &pR);
            expectWithinAbsoluteError(pL, 0.25f, 0.03f,
                                      "after ensure: newly added track sounds on live note-on");
            // 既に synth があれば no-op (再構築でボイスを飛ばさない): 押しっぱなしのまま呼んでも鳴り続ける
            s.engine.ensureLiveMidiTargetPrepared(*s.tm, 0);
            runBlocks(s.engine, 4, &pL, &pR);
            expect(pL > 0.1f, "ensure is a no-op when synth already exists (voice kept)");
        }
    }
};

static AudioEngineRealtimeTests audioEngineRealtimeTests;
