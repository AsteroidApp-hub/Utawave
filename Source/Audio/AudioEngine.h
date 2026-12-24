// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "AppAudioMix.h"
#include "AudioWorkerPool.h"
#include "Declicker.h"
#include "EngineMeters.h"
#include "EnginePlayHead.h"
#include "InputMonitor.h"
#include "LatencyCompensation.h"
#include "LiveMidi.h"
#include "Metronome.h"
#include "PlaybackBuilder.h"
#include "RecordingFeed.h"

/** 音のエンジン。機器を開き、曲を鳴らし、書き出す。
      AudioEngine.cpp           … 機器・再生 / 停止・曲の中身の差し替え (画面のスレッド)
      AudioEngine_Playback.cpp  … 1 ブロック分の音を作る (音のスレッド)
      AudioEngine_Export.cpp    … 書き出し (書き出しのスレッド)
    録音の書き込み・モニターの返し・メトロノーム・メーターなどは、それぞれの部品が受け持つ。
    音のスレッドでは、確保・ロック待ち・ファイルの読み書きをしない。音の計算は EngineParts.h に置き、
    再生と書き出しで同じものを使う。 */
class AudioEngine : public juce::AudioIODeviceCallback
{
public:
    AudioEngine();
    ~AudioEngine() override;
    void initialise();
    void shutdown();                            // トラックやクリップより先に呼ぶ

    // ── 部品 ──
    RecordingFeed&       getRecordingFeed()     { return recording; }
    InputMonitor&        getMonitor()           { return monitor; }
    Metronome&           getMetronome()         { return metronome; }
    EngineMeters&        getMeters()            { return meters; }
    LiveMidi&            getLiveMidi()          { return liveMidi; }
    AppAudioMix&         getAppAudio()          { return appAudio; }
    LatencyCompensation& getLatency()           { return latency; }
    PluginChain&         getMasterChain()       { return *masterChain; }
    juce::AudioFormatManager& getFormatManager(){ return formatManager; }

    // ── 機器 ──
    juce::AudioDeviceManager& getDeviceManager(){ return deviceManager; }
    double getSampleRate() const                { return currentSampleRate; }
    int    getBufferSize() const                { return currentBufferSize; }
    int    getNumInputChannels() const;
    juce::uint32 getCallbackCount() const       { return callbackCount.load(std::memory_order_relaxed); }   // 機器が止まったことに気付くため

    // ── 再生 ──
    void play();
    void stop();
    void rewind();
    void setPosition(double seconds)            { currentPosition.store(seconds); }
    bool isCurrentlyPlaying() const             { return playing.load(); }
    double getCurrentPositionSeconds() const    { return currentPosition.load(); }
    void setLoopRange(double startSecs, double endSecs, bool active);
    int  getLoopWrapCount() const               { return loop.wraps.load(); }
    void resetLoopWrapCount()                   { loop.wraps.store(0); }

    // ── 曲の中身 ──
    void setAppSettings(const AppSettings&);
    void setMasterGain(float gain)              { masterGain.store(gain); }
    void preparePlayback(TrackManager&);        // 今の中身で作り直して、鳴らすものを差し替える
    // 編集の後に呼ぶ。再生中ならすぐ作り直し、停止中なら次に再生する時に作り直す
    void invalidatePlayback();
    // 編集で外したクリップを渡す。まだ鳴らしているかもしれないので、使い終わってから消す
    void deferClipDestruction(std::vector<std::unique_ptr<AudioClip>>&&);
    // 何も鳴らさない状態にして、音のスレッドがトラックを手放すまで待つ。トラックを消す直前に呼ぶ
    void clearPlayback();
    void refreshGainEnvelopes();                // 再生中に編集された音量カーブを渡す (定期処理から)

    // ── 停止中にも使うプラグイン ──
    // モニターの返しに使うトラックの入力と INS。chain が無ければ、そのままの音を返す
    void setMonitorChain(PluginChain* chain, int inputCh, bool stereo, float pan, float volumeDb);
    void ensureLiveChainPrepared(PluginChain&);
    // MIDI キーボードで鳴らすトラックの音源を用意する (停止中に足したトラックは、まだ無い)。用意済みなら何もしない
    void ensureLiveMidiTargetPrepared(TrackManager&, int trackIdx);
    void setAnyTrackRecArmed(bool b)            { anyTrackRecArmed.store(b); }   // 停止中も、入力のメーターを動かす

    // ── 配信ミラー ── 最後に出来上がった音を、もう 1 つの機器へ渡す。nullptr でやめる
    void setMirrorRing(std::shared_ptr<StreamMirrorRing>);

    // ── 書き出し ──
    // [startSec, endSec) を 2 ch で out に描く。先に preparePlayback しておくこと。
    // includeTracks = 混ぜるトラック (ミュートとソロは見ない)。空なら、ミュートとソロに従って全部。
    // includeClick = クリックも混ぜる。preFader = 音量・パン・INS などを通さない
    void renderOfflineRange(double startSec, double endSec, juce::AudioBuffer<float>& out,
                            std::function<void(double)> progress = {}, const std::vector<int>& includeTracks = {},
                            bool preFader = false, bool includeClick = false, std::function<bool()> shouldCancel = {});

    // ── アプリの設定 ──
    void setDiskStreamingEnabled(bool b)        { diskStreamingEnabled.store(b); }   // 音声ファイルの先読み
    bool isDiskStreamingEnabled() const         { return diskStreamingEnabled.load(); }
    // トラックの描画を複数のコアに分ける。足し合わせは 1 本で行うので、どちらでも同じ音になる
    void setMulticoreAudioEnabled(bool b)       { multicoreEnabled.store(b); }
    bool isMulticoreAudioEnabled() const        { return multicoreEnabled.load(); }

    // ── 機器から呼ばれる ──
    void audioDeviceIOCallbackWithContext(const float* const* in, int numIn, float* const* out, int numOut,
                                          int numSamples, const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart(juce::AudioIODevice*) override;
    void audioDeviceStopped() override;

    // ── テスト用 ──
    int    getAudioWorkerCount() const                  { return workerPool.getNumWorkers(); }
    void   setForcedAudioWorkerCountForTests(int n)     { forcedWorkerCount = n; }   // −1 = コアの数から決める
    void   setOfflineRenderActiveForTests(bool v)       { offlineRenderActive.store(v); }
    size_t getPendingGraveyardSizeForTests() const      { return builder.getNumKept(); }

private:
    struct OfflineRender;                       // 書き出し 1 回分

    void prepareForNewDevice();
    int  workersToUse() const;
    bool waitForCallbackToLeave() const;
    void publishSnapshot(std::shared_ptr<PlaybackSnapshot>);

    // 1 回分の処理で使うもの。設定やトラックの一覧は、先頭で 1 回だけ受け取る
    struct Segment
    {
        const float* const* in  { nullptr };
        float* const*       out { nullptr };
        int numIn { 0 }, numOut { 0 }, n { 0 };
        std::shared_ptr<PlaybackSnapshot>            snap;
        std::shared_ptr<const RecordingFeed::Config> rec;
        std::shared_ptr<const AppSettings>           settings;
        std::shared_ptr<const InputMonitor::Source>  monitor;
        std::shared_ptr<StreamMirrorRing>            mirror;
        std::shared_ptr<const AppAudioMix::Voices>   apps;
        bool   monitoring { false };
        bool   anySolo    { false };
        int    liveTarget { -1 };               // MIDI キーボードで弾くトラック
        double pos        { 0.0 };              // 再生位置 (再生中のみ。end は次のブロックの先頭)
        double end        { 0.0 };

        bool isMonitorChain(const PluginChain& c) const { return monitoring && monitor->chain == &c; }
    };
    struct MidiRestart { bool stopNotes { false }, resendState { false }; };

    void processSegment(const float* const* in, int numIn, float* const* out, int numOut, int numSamples);
    void processStopped(Segment&);
    void processPlaying(Segment&);
    // 停止中
    void mixPreview(Segment&, const Track*, int trackIdx, const juce::AudioBuffer<float>&);
    void previewSynths(Segment&);
    bool canPreviewInserts(const Segment&, PluginChain&) const;
    void previewTrackInserts(Segment&);
    void flushOldLiveTarget(Segment&);
    void previewLiveInserts(Segment&, bool justStopped);
    // 再生中
    void renderAudioTracks(Segment&);
    void renderAudioTrack(Segment&, int trackIdx, Track*);
    void addTrackOut(Segment&, const Track*, int trackIdx, const juce::AudioBuffer<float>&);
    MidiRestart checkMidiContinuity(Segment&);
    void renderMidiTracks(Segment&);
    const juce::AudioBuffer<float>& renderMidiTrack(Segment&, PlaybackSnapshot::Midi&, InternalSynth&, MidiRestart);
    void mixFolderBuses(Segment&);
    void mixReverbBus(Segment&);
    void advancePosition(Segment&);
    // どちらでも
    void mixInputMonitoring(Segment&);
    void pushMirror(const Segment&);

    // ── 機器 ──
    juce::AudioDeviceManager  deviceManager;
    juce::AudioFormatManager  formatManager;
    double                    currentSampleRate { 48000.0 };
    int                       currentBufferSize { 512 };
    std::atomic<juce::uint32> callbackCount     { 0 };
    // コールバックの入口と出口で 1 ずつ進める。書き出しが「前から動いていたコールバックが抜けた」ことを確かめる
    std::atomic<juce::uint32> callbackEntered { 0 }, callbackLeft { 0 };

    // ── 曲の中身 ──
    PlaybackBuilder           builder           { formatManager };        // snapshot より後に消える (先読みのスレッドを持つ)
    SharedWithAudio<PlaybackSnapshot>  snapshot { std::make_shared<PlaybackSnapshot>() };
    AppSettings               appSettings;                                // 画面のスレッド用。下は音のスレッド用
    SharedWithAudio<const AppSettings> songSettings { std::make_shared<const AppSettings>() };
    std::unique_ptr<PluginChain>       masterChain;
    std::atomic<float>        masterGain        { 1.0f };
    TrackManager*             lastTrackManager  { nullptr };
    std::atomic<bool>         playbackDirty     { false };                // 停止中に編集された。次の再生で作り直す

    // ── 再生 ──
    std::atomic<bool>         playing           { false };
    std::atomic<double>       currentPosition   { 0.0 };
    LoopRange                 loop;
    std::atomic<bool>         offlineRenderActive { false };              // 書き出し中。同じプラグインを使うものを休ませる
    std::atomic<bool>         diskStreamingEnabled { true }, multicoreEnabled { true }, anyTrackRecArmed { false };

    // ── 部品 ──
    RecordingFeed             recording;
    InputMonitor              monitor;
    Metronome                 metronome;
    EngineMeters              meters;
    LiveMidi                  liveMidi;
    AppAudioMix               appAudio;
    LatencyCompensation       latency;
    SharedWithAudio<StreamMirrorRing> mirrorRing;
    AudioWorkerPool           workerPool;
    int                       forcedWorkerCount { -1 };
    static constexpr int      kMinTracksForThreads = 4;                   // これより少なければ、分けるほうが遅い

    // ── 音のスレッドだけが使うもの ──
    EnginePlayHead            playHead;
    juce::AudioBuffer<float>  workBuffer, previewBuf;
    juce::MidiBuffer          noMidi, synthMidi;
    std::vector<std::pair<int, Track*>> activeTracks;
    juce::Reverb              reverb;                                     // トラックの Rev を集めて 1 つで掛ける
    MixBus                    reverbSend;
    bool                      reverbDirty { false };
    Declicker                 declicker;
    std::atomic<juce::uint32> playbackGen { 0 };                          // 中身を差し替えるたびに増える (つなぎ目を滑らかにする)
    juce::uint32              seenGen { 0 };
    bool                      midiFlushOnPlay { true };                   // 再生を始める時に、残った音を止める
    std::atomic<double>       lastBlockPosEnd { -1.0 };                   // −1 = 続きではない (作り直した時に画面側も書く)

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AudioEngine)
};
