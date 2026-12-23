// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "AudioEngine.h"
#include "ClipFades.h"
#include "EngineParts.h"
#include "../Tracks/TrackManager.h"
#include "../Tracks/MidiClip.h"
#include "../VST/PluginChain.h"
#include "../MIDI/InternalSynth.h"
#include "AudioDeviceSettings.h"
#include "FileStreamVoice.h"
#include <cmath>
#include <unordered_map>

using namespace EngineParts;

void AudioEngine::previewMidiNote(int trackIdx, int note, float velocity, bool isOn)
{
    const juce::ScopedLock sl(previewMidiLock);
    pendingPreviewMidi.push_back({ trackIdx, note, velocity, isOn });
}

void AudioEngine::pushLiveMidi(const juce::MidiMessage& msg)
{
    const juce::ScopedLock sl(liveMidiLock);
    // MIDI スレッド側で先に確保しておく (audio の trylock を realloc 中に外させない)
    if (pendingLiveMidi.capacity() < 600)
        pendingLiveMidi.reserve(600);
    // audio callback が止まっている (デバイス停止等) 間に無限に溜めない。
    // 溜まった分は stale なので捨てるが、note-off も一緒に落ちるため all-notes-off を仕込み、
    // callback 再開時に押しっぱなしノートが残らないようにする (synth / chain の両方が drain で受ける)
    if (pendingLiveMidi.size() >= 512)
    {
        pendingLiveMidi.clear();
        for (int ch = 1; ch <= 16; ++ch)
            pendingLiveMidi.push_back(juce::MidiMessage::allNotesOff(ch));
    }
    pendingLiveMidi.push_back(msg);
}

// ── 録音設定スナップショットの公開・回収 (recLock の lock-free 化) ──
void AudioEngine::publishRecConfig(std::shared_ptr<const RecordingConfig> next, bool drain)
{
    std::shared_ptr<const RecordingConfig> old;
    {
        const juce::SpinLock::ScopedLockType l(recConfigLock);
        old = std::move(activeRecConfig);
        activeRecConfig = std::move(next);
    }
    // teardown (writer 破棄を伴う) のときだけ、audio thread が旧 config を手放すまで待つ。
    // これにより呼び出し側が直後に ThreadedWriter を破棄しても UAF にならない (旧 recLock のバリア相当)。
    if (drain && old != nullptr)
    {
        // 通常は 1 ブロックで解消。500ms 超は audio thread 停止等の異常なので打ち切る
        // (UI ハング防止。打ち切り時も retiredRecConfigs が参照を保持する)
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 500.0;
        while (old.use_count() > 1)
        {
            if (juce::Time::getMillisecondCounterHiRes() > deadline)
            {
                DBG("AudioEngine: recording config drain timed out (audio thread stalled?)");
                jassertfalse;
                break;
            }
            juce::Thread::yield();
        }
    }
    {
        const juce::ScopedLock r(reclaimLock);
        if (old) retiredRecConfigs.push_back(std::move(old));
    }
    sweepRetiredRecConfigs();
}

// retiredRecConfigs も message + 書き出し bg スレッドから触られうるため reclaimLock で直列化する。
void AudioEngine::sweepRetiredRecConfigs()
{
    const juce::ScopedLock r(reclaimLock);
    retiredRecConfigs.erase(
        std::remove_if(retiredRecConfigs.begin(), retiredRecConfigs.end(),
                       [](const std::shared_ptr<const RecordingConfig>& c) { return c.use_count() == 1; }),
        retiredRecConfigs.end());
}

// ── モニター FX チェーン config の公開 (recConfig と同じ作法) ──
void AudioEngine::publishMonConfig(std::shared_ptr<const MonitorConfig> next, bool drain)
{
    std::shared_ptr<const MonitorConfig> old;
    {
        const juce::SpinLock::ScopedLockType l(monConfigLock);
        old = std::move(activeMonConfig);
        activeMonConfig = std::move(next);
    }
    // drain (チェーン破棄を伴う = Track 削除) のときだけ、audio thread が旧 config を手放すまで待つ。
    // これにより呼び出し側が直後に Track (= その PluginChain) を破棄しても UAF にならない。
    if (drain && old != nullptr)
    {
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 500.0;
        while (old.use_count() > 1)
        {
            if (juce::Time::getMillisecondCounterHiRes() > deadline)
            {
                DBG("AudioEngine: monitor config drain timed out (audio thread stalled?)");
                jassertfalse;
                break;
            }
            juce::Thread::yield();
        }
    }
    {
        const juce::ScopedLock r(reclaimLock);
        if (old) retiredMonConfigs.push_back(std::move(old));
    }
    sweepRetiredMonConfigs();
}

void AudioEngine::sweepRetiredMonConfigs()
{
    const juce::ScopedLock r(reclaimLock);
    retiredMonConfigs.erase(
        std::remove_if(retiredMonConfigs.begin(), retiredMonConfigs.end(),
                       [](const std::shared_ptr<const MonitorConfig>& c) { return c.use_count() == 1; }),
        retiredMonConfigs.end());
}

// ── 配信ミラー出力リングの公開 ──
// monConfig 等と違い drain (audio が手放すまで待つ) はしない: リングは呼び出し側
// (StreamMirrorOutput) も shared_ptr で所有するため use_count で「audio だけが残り」を
// 判定できず、また shared_ptr 所有そのものが UAF を防ぐ。退役リストが解放まで保持する
// ことで「audio thread が最後の所有者になって解放する」ことだけを防ぐ (回収は次の公開
// またはエンジン破棄時の message thread)。
void AudioEngine::publishMirrorRing(std::shared_ptr<StreamMirrorRing> next)
{
    std::shared_ptr<StreamMirrorRing> old;
    {
        const juce::SpinLock::ScopedLockType l(mirrorRingLock);
        old = std::move(activeMirrorRing);
        activeMirrorRing = std::move(next);
    }
    {
        const juce::ScopedLock r(reclaimLock);
        if (old) retiredMirrorRings.push_back(std::move(old));
    }
    sweepRetiredMirrorRings();
}

void AudioEngine::sweepRetiredMirrorRings()
{
    const juce::ScopedLock r(reclaimLock);
    retiredMirrorRings.erase(
        std::remove_if(retiredMirrorRings.begin(), retiredMirrorRings.end(),
                       [](const std::shared_ptr<StreamMirrorRing>& c) { return c.use_count() == 1; }),
        retiredMirrorRings.end());
}

void AudioEngine::setMirrorRing(std::shared_ptr<StreamMirrorRing> ring)
{
    if (ring != nullptr)
        ring->reset(currentSampleRate);   // 公開前にソース SR を確定 (以降のデバイス再起動は aboutToStart が追従)
    publishMirrorRing(std::move(ring));
}

// ── アプリ音声取り込み voice 集合の公開 (mirror と同じ作法・drain 無し) ──
// voice (中のリング) は呼び出し側 (MainComponent) も shared_ptr で所有するため use_count で
// 「audio だけが残り」を判定できない。退役リストが「audio thread が最後の所有者になって
// 解放する」ことだけを防ぐ。voice は Track* を持たないのでトラック削除の drain は不要。
void AudioEngine::publishAppCaptureVoices(std::shared_ptr<const AppCaptureVoices> next)
{
    std::shared_ptr<const AppCaptureVoices> old;
    {
        const juce::SpinLock::ScopedLockType l(appCaptureRingLock);
        old = std::move(activeAppCapVoices);
        activeAppCapVoices = std::move(next);
    }
    {
        const juce::ScopedLock r(reclaimLock);
        if (old) retiredAppCapVoices.push_back(std::move(old));
    }
    sweepRetiredAppCaptureVoices();
}

void AudioEngine::sweepRetiredAppCaptureVoices()
{
    const juce::ScopedLock r(reclaimLock);
    retiredAppCapVoices.erase(
        std::remove_if(retiredAppCapVoices.begin(), retiredAppCapVoices.end(),
                       [](const std::shared_ptr<const AppCaptureVoices>& c) { return c.use_count() == 1; }),
        retiredAppCapVoices.end());
}

void AudioEngine::setAppCaptureVoices(std::shared_ptr<const AppCaptureVoices> voices)
{
    publishAppCaptureVoices(std::move(voices));
}

bool AudioEngine::hasAppCaptureVoices()
{
    const juce::SpinLock::ScopedLockType l(appCaptureRingLock);
    return activeAppCapVoices != nullptr && !activeAppCapVoices->empty();
}

// clearPlayback 用: 退役した voice config を audio thread が手放すまで待つ (500ms 上限)。
// config vector は engine (active/retired) と audio の一時 grab しか持たないため必ず収束する
// (MainComponent が持つのは個々の voice で、この vector ではない)
void AudioEngine::drainRetiredAppCapVoices()
{
    const auto deadline = juce::Time::getMillisecondCounter() + 500;
    for (;;)
    {
        {
            const juce::ScopedLock r(reclaimLock);
            bool busy = false;
            for (auto& c : retiredAppCapVoices)
                if (c.use_count() > 1) { busy = true; break; }
            if (!busy) { retiredAppCapVoices.clear(); return; }
        }
        if (juce::Time::getMillisecondCounter() > deadline) { jassertfalse; return; }
        juce::Thread::sleep(1);
    }
}

void AudioEngine::ensureLiveChainPrepared(PluginChain& chain)
{
    wireChainLatencyCallback(chain);
    if (chain.getActivePluginCountAtomic() > 0
        && currentSampleRate > 0.0 && currentBufferSize > 0
        && !chain.isPreparedFor(currentSampleRate, currentBufferSize))
        chain.prepareToPlay(currentSampleRate, currentBufferSize);
}

void AudioEngine::wireChainLatencyCallback(PluginChain& chain)
{
    // PluginChain の AsyncUpdater 経由でメッセージスレッドから呼ばれる (audio thread からは来ない)
    chain.onLatencyChanged = [this] { invalidatePlayback(); };
}

void AudioEngine::setMonitorChain(PluginChain* chain, int inputCh, bool stereo, float pan, float volumeDb)
{
    // 停止中モニタでも audio thread が processBlock できるよう、現 SR/blockSize で prepare しておく
    // (未 prepare のプラグインを叩くとクラッシュしうる)。既に同設定なら何もしない (再 prepare で
    // プラグイン状態がリセットされてグリッチになるのを避ける)。prepare は message thread・
    // PluginChain::chainLock が audio thread の processBlock と直列化する。
    if (chain != nullptr)
        wireChainLatencyCallback(*chain);
    if (chain != nullptr && chain->getActivePluginCountAtomic() > 0
        && currentSampleRate > 0.0 && currentBufferSize > 0
        && !chain->isPreparedFor(currentSampleRate, currentBufferSize))
        chain->prepareToPlay(currentSampleRate, currentBufferSize);

    auto next = std::make_shared<MonitorConfig>();
    next->chain   = chain;
    next->inputCh = inputCh;
    next->stereo  = stereo;
    next->pan     = pan;
    next->gain    = juce::Decibels::decibelsToGain(volumeDb);
    // チェーンの破棄は伴わない (Track 所有・削除時は clearPlayback が drain する)。drain 不要。
    publishMonConfig(std::move(next), /*drain=*/ false);
}

void AudioEngine::setRecordingTarget(juce::AudioFormatWriter::ThreadedWriter* writer,
                                     LiveRecordingBuffer* liveBuffer, int inputCh, bool stereo)
{
    std::vector<RecordingTarget> targets;
    if (writer != nullptr) targets.push_back({ writer, liveBuffer, inputCh, stereo });
    setRecordingTargets(std::move(targets));
}

void AudioEngine::setRecordingTargets(std::vector<RecordingTarget> targets)
{
    auto next = std::make_shared<RecordingConfig>();
    // 遡及録音の設定は現 config から引き継ぐ (この API は targets のみ差し替える)。
    {
        const juce::SpinLock::ScopedLockType l(recConfigLock);
        if (activeRecConfig)
        {
            next->retro        = activeRecConfig->retro;
            next->retroLiveBuf = activeRecConfig->retroLiveBuf;
            next->retroInputCh = activeRecConfig->retroInputCh;
            next->retroStereo  = activeRecConfig->retroStereo;
        }
    }
    if (! targets.empty())
    {
        next->targets = std::move(targets);
        // 新しい録音セッションの開始: 実書き込み開始位置マーカーをリセットする。
        // config 公開前に store するので、audio thread が新 config で書き始めるより
        // 必ず先になる (teardown の空の targets ではリセットしない: 停止処理が
        // クリップ配置のためこの値を読むのは teardown の後)
        recFirstWritePos.store(-1.0);
    }
    // 既存ターゲットを破棄するため teardown バリアを張る (録音停止時の writer.reset() 前提)。
    publishRecConfig(std::move(next), /*drain=*/ true);
}

void AudioEngine::clearRecordingTargets()
{
    auto next = std::make_shared<RecordingConfig>();
    {
        const juce::SpinLock::ScopedLockType l(recConfigLock);
        if (activeRecConfig)   // 遡及録音設定は維持し、targets だけ空にする
        {
            next->retro        = activeRecConfig->retro;
            next->retroLiveBuf = activeRecConfig->retroLiveBuf;
            next->retroInputCh = activeRecConfig->retroInputCh;
            next->retroStereo  = activeRecConfig->retroStereo;
        }
    }
    publishRecConfig(std::move(next), /*drain=*/ true);
}

void AudioEngine::setRetrospectiveTarget(juce::AudioFormatWriter::ThreadedWriter* writer,
                                         LiveRecordingBuffer* liveBuf, int inputCh, bool stereo)
{
    auto next = std::make_shared<RecordingConfig>();
    {
        const juce::SpinLock::ScopedLockType l(recConfigLock);
        if (activeRecConfig) next->targets = activeRecConfig->targets;   // targets は維持
    }
    next->retro        = writer;
    next->retroLiveBuf = liveBuf;
    next->retroInputCh = inputCh;
    next->retroStereo  = stereo;
    // 新しい遡及キャプチャの開始: 実書き込み開始位置マーカーをリセット
    // (setRecordingTarget と同じ作法。解除時はリセットしない = 停止処理が配置で読む)
    if (writer != nullptr)
        retroFirstWritePos.store(-1.0);
    // writer==nullptr の確定時に直後 retroWriter.reset() するため teardown バリアを張る。
    publishRecConfig(std::move(next), /*drain=*/ true);
}

void AudioEngine::setRetrospectiveLiveBuffer(LiveRecordingBuffer* liveBuf)
{
    auto next = std::make_shared<RecordingConfig>();
    {
        const juce::SpinLock::ScopedLockType l(recConfigLock);
        if (activeRecConfig) *next = *activeRecConfig;
    }
    next->retroLiveBuf = liveBuf;
    // liveBuffer の所有は Track 側。ここで writer は破棄しないため drain 不要。
    publishRecConfig(std::move(next), /*drain=*/ false);
}

// ── アプリ設定の公開 (audio スレッドのメトロノーム区間が読む bpmChanges/meterChanges の data race 回避) ──
void AudioEngine::setAppSettings(const AppSettings& s)
{
    appSettings = s;  // UI スレッド読み出し用 (preparePlayback の autoCrossfade / zeroCrossingFade)

    // audio スレッド読み出し用スナップショットを公開する (message thread からのみ呼ばれる前提)。
    auto snap = std::make_shared<const AppSettings>(s);
    std::shared_ptr<const AppSettings> old;
    {
        const juce::SpinLock::ScopedLockType l(appSettingsLock);
        old = std::move(activeAppSettings);
        activeAppSettings = std::move(snap);
    }
    {
        const juce::ScopedLock r(reclaimLock);
        if (old) retiredAppSettings.push_back(std::move(old));
    }
    sweepRetiredAppSettings();
}

void AudioEngine::sweepRetiredAppSettings()
{
    const juce::ScopedLock r(reclaimLock);
    retiredAppSettings.erase(
        std::remove_if(retiredAppSettings.begin(), retiredAppSettings.end(),
                       [](const std::shared_ptr<const AppSettings>& a) { return a.use_count() == 1; }),
        retiredAppSettings.end());
}

AudioEngine::AudioEngine()
    : masterChain(std::make_unique<PluginChain>())
{
    // activeSnapshot / activeRecConfig / activeAppSettings は常に非 null に保つ
    // (audio thread の null チェックを不要にする)。
    activeSnapshot    = std::make_shared<PlaybackSnapshot>();
    activeRecConfig   = std::make_shared<const RecordingConfig>();
    activeAppSettings = std::make_shared<const AppSettings>();
    activeMonConfig   = std::make_shared<const MonitorConfig>();
    wireChainLatencyCallback(*masterChain);
    formatManager.registerBasicFormats();

    // ディスクストリーミングの先読みスレッドを起動 (エンジン存続中ずっと走る。
    // クライアント = FileStreamVoice が無い間はイベント待ちでスリープ)。
    streamThread.startThread();
}

AudioEngine::~AudioEngine()
{
    shutdown();
}

void AudioEngine::initialise()
{
    auto err = AudioDeviceSettings::initialise(deviceManager, 2, 2);
    if (err.isNotEmpty())
        DBG("AudioEngine init error: " << err);

    deviceManager.addAudioCallback(this);
}

void AudioEngine::shutdown()
{
    deviceManager.removeAudioCallback(this);   // 以後 audio thread は来ない
    workerPool.stop();                         // マルチコアワーカーを停止 (audio 停止後)

    // 先読みボイスを全て解放してからスレッドを停止する。ボイスを握っているのは
    // activeSnapshot / retiredSnapshots / voicePool の 3 か所なので、空スナップショットへ
    // 差し替えて手放す。各ボイス dtor は removeTimeSliceClient で当該スライス完了を待つ
    // (まだ streamThread は生きている)。最後にスレッドを止める。
    { const juce::SpinLock::ScopedLockType l(snapshotLock);
      activeSnapshot = std::make_shared<PlaybackSnapshot>(); }
    {
        const juce::ScopedLock sl(reclaimLock);
        retiredSnapshots.clear();
    }
    // 遅延破棄待ちのクリップもここで解放する。~AudioEngine のメンバ破棄まで残すと、
    // MainComponent では trackManager (AudioClip の thumbnail が参照する thumbnailCache の
    // TimeSliceThread を所有) が audioEngine より後に宣言 = 先に破棄されるため、
    // ~AudioThumbnail → removeTimeSliceClient が破棄済みスレッドを触って落ちる (crash id37)。
    // ~MainComponent 本体は trackManager 生存中に shutdown() を呼ぶのでここが安全な解放点。
    pendingGraveyard.clear();
    voicePool.clear();
    streamThread.stopThread(2000);

    mixer.releaseResources();
    deviceManager.closeAudioDevice();
}

void AudioEngine::play()
{
    // 停止中の編集で dirty が立っていたら、再生開始前に再構築する。
    // (UAF防止: 編集後の古い PlaybackClip ポインタを掃除してからオーディオスレッドへ)
    if (playbackDirty.load() && lastTrackManager != nullptr)
        preparePlayback(*lastTrackManager);

    playing.store(true);
}

void AudioEngine::stop()
{
    playing.store(false);
    clickResetPending.store(true, std::memory_order_relaxed);  // メトロノームの拍カウントリセット (audio 側で反映)
    // 全 synth に「全ノートオフ」をキュー経由で送信し、stuck note を防ぐ。
    // trackIdx < 0 = 現スナップショットの全 synth が対象 (audio thread が解釈)。
    {
        const juce::ScopedLock sl(previewMidiLock);
        pendingPreviewMidi.push_back({ /*trackIdx=*/ -1, /*note=*/ -1, 0.0f, false });
    }
    // 退役スナップショットの回収は publishSnapshot 内の sweep に任せる (stop() は書き出し経路から
    // message thread 以外で呼ばれうるため、ここで retiredSnapshots を触らない)。
}

void AudioEngine::rewind()
{
    playing.store(false);
    currentPosition.store(0.0);
    const juce::ScopedLock sl(previewMidiLock);
    pendingPreviewMidi.push_back({ /*trackIdx=*/ -1, /*note=*/ -1, 0.0f, false });
}

// 新スナップショットを公開し、旧を退役リストへ。解放可能になった退役を回収する (UI thread)。
void AudioEngine::publishSnapshot(std::shared_ptr<PlaybackSnapshot> next)
{
    std::shared_ptr<PlaybackSnapshot> old;
    {
        const juce::SpinLock::ScopedLockType l(snapshotLock);
        old = std::move(activeSnapshot);
        activeSnapshot = std::move(next);
    }
    playbackGen.fetch_add(1, std::memory_order_relaxed);  // デクリック: 切替を audio thread に通知
    {
        const juce::ScopedLock r(reclaimLock);
        if (old) retiredSnapshots.push_back(std::move(old));
    }
    sweepRetiredSnapshots();
}

// use_count()==1 (= この retiredSnapshots だけが保持、audio/export は手放した) の退役を解放する。
// 解放は呼び出した非 audio スレッド上で起こる (audio thread が最後の所有者になることはない)。
// retiredSnapshots は message + 書き出し bg スレッドから触られうるため reclaimLock で直列化する。
void AudioEngine::sweepRetiredSnapshots()
{
    const juce::ScopedLock r(reclaimLock);
    retiredSnapshots.erase(
        std::remove_if(retiredSnapshots.begin(), retiredSnapshots.end(),
                       [](const std::shared_ptr<PlaybackSnapshot>& s) { return s.use_count() == 1; }),
        retiredSnapshots.end());
}

// audio thread (と export) が old スナップショットを手放すまで UI thread で待つ。
// activeSnapshot は既に差し替え済みなので、余分な参照は現ブロックを処理中のコピーのみ。
// 1 ブロック (数ミリ秒) で解消する。旧 playbackLock の「現ブロック完了待ち」を等価再現する
// UAF バリア (呼び出し側が直後に AudioClip/Track を破棄しても安全にする)。
void AudioEngine::drainOldSnapshot(const std::shared_ptr<PlaybackSnapshot>& old)
{
    if (old == nullptr) return;
    // 通常は 1 オーディオブロック (数ミリ秒) で解消する。500ms 待っても手放されない場合は
    // audio thread の停止等の異常なので、UI を巻き込んでハングしないよう打ち切る
    // (打ち切り時の旧スナップショットは retiredSnapshots が保持し続けるので即 UAF にはならない)。
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 500.0;
    while (old.use_count() > 1)
    {
        if (juce::Time::getMillisecondCounterHiRes() > deadline)
        {
            DBG("AudioEngine::drainOldSnapshot timed out (audio thread stalled?)");
            jassertfalse;
            break;
        }
        juce::Thread::yield();
    }
}

void AudioEngine::applyTrackDelay(std::vector<TrackDelay>& delays, int trackIdx,
                                  juce::AudioBuffer<float>& trackBuf, int numSamples)
{
    if (trackIdx < 0 || trackIdx >= (int)delays.size()) return;
    applyDelayLine(delays[(size_t)trackIdx], trackBuf, numSamples);
}

void AudioEngine::applyDelayLine(TrackDelay& d, juce::AudioBuffer<float>& buf, int numSamples)
{
    if (d.delaySamples == 0) return;            // 遅延不要 = 最遅トラック自身
    const int bufLen = d.buf.getNumSamples();
    if (bufLen <= 0) return;

    // 一度に扱える最大チャンク = bufLen - delaySamples。通常は preparePlayback が
    // 「最大遅延 + blockSize」で確保するので numSamples がそのまま収まるが、**再生中の
    // デバイス再起動 (バッファサイズ変更) 直後**は旧 blockSize で確保したままの遅延ラインに
    // 大きい numSamples が来ることがあり、旧実装 (一括コピー) はバッファ範囲外へ書いて
    // ヒープを破壊していた (Release は境界チェック無し・実クラッシュ id46 の原因)。
    // チャンク分割なら任意の numSamples を境界内で処理でき、遅延の意味も保たれる
    // (numSamples <= maxChunk の通常時は 1 周で旧実装と完全に同じ動作)。
    const int maxChunk = bufLen - d.delaySamples;
    if (maxChunk <= 0) return;                  // 遅延がバッファ長以上 (再構築待ちの不整合) = 素通り

    for (int done = 0; done < numSamples; )
    {
        const int n = juce::jmin(maxChunk, numSamples - done);

        // Step 1: buf → 循環バッファへ書き込み（ラップ分割）
        const int wp = d.writePos;
        int firstChunk  = juce::jmin(n, bufLen - wp);
        int secondChunk = n - firstChunk;
        for (int ch = 0; ch < juce::jmin(2, buf.getNumChannels()); ++ch)
        {
            d.buf.copyFrom(ch, wp, buf, ch, done, firstChunk);
            if (secondChunk > 0)
                d.buf.copyFrom(ch, 0,  buf, ch, done + firstChunk, secondChunk);
        }

        // Step 2: 循環バッファから delaySamples 遅れた位置を読み出して buf 上書き
        int rp = (wp - d.delaySamples + bufLen) % bufLen;
        firstChunk  = juce::jmin(n, bufLen - rp);
        secondChunk = n - firstChunk;
        for (int ch = 0; ch < juce::jmin(2, buf.getNumChannels()); ++ch)
        {
            buf.copyFrom(ch, done,              d.buf, ch, rp, firstChunk);
            if (secondChunk > 0)
                buf.copyFrom(ch, done + firstChunk, d.buf, ch, 0, secondChunk);
        }

        d.writePos = (wp + n) % bufLen;
        done += n;
    }
}

void AudioEngine::clearPlayback()
{
    // clips/midi を空にした「クリア」スナップショットを公開する。synths は引き継ぐ
    // (synths は AudioClip/Track を参照しないので UAF 安全。clearPlayback→preparePlayback の
    //  流れで MIDI ボイス状態を保つため)。
    std::shared_ptr<PlaybackSnapshot> old;
    { const juce::SpinLock::ScopedLockType l(snapshotLock); old = activeSnapshot; }

    auto cleared = std::make_shared<PlaybackSnapshot>();
    if (old) cleared->synths = old->synths;   // ボイス状態を保つ (clips/midi/buffers は空)

    { const juce::SpinLock::ScopedLockType l(snapshotLock); activeSnapshot = cleared; }
    playbackGen.fetch_add(1, std::memory_order_relaxed);  // デクリック: 切替を audio thread に通知

    // UAF バリア: この後に呼び出し側が AudioClip/Track を破棄しても、audio thread が旧スナップショット
    // (破棄予定の AudioClip*/Track* を参照する PlaybackClip 群) を読まないことを保証する。
    // 旧 playbackLock 取得が果たしていた「audio thread の現ブロック完了待ち」を等価再現する。
    drainOldSnapshot(old);
    {
        const juce::ScopedLock r(reclaimLock);
        if (old) retiredSnapshots.push_back(std::move(old));
    }
    sweepRetiredSnapshots();

    // モニター FX チェーンも空にして drain する。この後に呼び出し側が Track (= その PluginChain) を
    // 破棄しても、audio thread が旧 config 経由でチェーンを叩かないことを保証する (UAF バリア)。
    publishMonConfig(std::make_shared<MonitorConfig>(), /*drain=*/ true);

    // アプリケーショントラックの voice 集合も空にして drain する (voice の chain = Track 所有の
    // UAF バリア)。voice/リング自体は MainComponent が所有し続け、次の syncAppCaptureTracks
    // tick が現存トラックから再公開する (その間の取り込み音は ~50ms 途切れるだけ)
    publishAppCaptureVoices(nullptr);
    drainRetiredAppCapVoices();

    // allNotesOff は audio thread が processBlock で Voice 集合を触っている最中に
    // UI thread から直接呼ぶと未定義動作になりうるため、stop()/rewind() と同じく
    // MIDI イベントキュー経由で audio thread にリクエストする (trackIdx<0 = 全 synth)。
    const juce::ScopedLock ml(previewMidiLock);
    pendingPreviewMidi.push_back({ /*trackIdx=*/ -1, /*note=*/ -1, 0.0f, false });
}

void AudioEngine::deferClipDestruction(std::vector<std::unique_ptr<AudioClip>>&& clips)
{
    // すぐに破棄せず保持する。次の preparePlayback で公開スナップショットの graveyard へ移し、
    // それを参照する旧スナップショットが回収される時に (message thread 上で) 解放される。
    for (auto& c : clips)
        if (c) pendingGraveyard.push_back(std::move(c));
}

void AudioEngine::invalidatePlayback()
{
    // 編集後フック。ここでは clearPlayback() を呼ばない (再生中編集での「一瞬の停止」回避)。
    // 理由: AudioClip を取り除く破棄系編集は editBeforeChangeCb (= deferClipDestruction) でクリップの
    // 所有権を遅延破棄へ渡し、参照中スナップショットが回収されるまで AudioClip を延命する (即破棄せず
    // UAF を防ぐ)。よってこの時点で活きているスナップショットは常に valid なクリップを参照しており、
    // 空にせず安全に新スナップショットへ置き換えられる。
    //  - 再生中: preparePlayback で新スナップショットを構築し直接公開する。旧→新へ atomic に
    //    切り替わるため空 (無音) 窓・drain が無く、他トラックも止まらず滑らかに遷移する。
    //  - 停止中: dirty を立て、次の play() の冒頭で再構築する。
    // 注: Track 自体を破棄するトラック削除は別途明示 clearPlayback() を使う (Track* のダングリング対策)。
    if (playing.load() && lastTrackManager != nullptr)
        preparePlayback(*lastTrackManager);
    else
        playbackDirty.store(true);
}

void AudioEngine::ensureLiveMidiTargetPrepared(TrackManager& tm, int trackIdx)
{
    // 停止中の編集は playbackDirty を立てるだけで再構築しないため、新規追加した MIDI トラックは
    // activeSnapshot に synth が無い (index も範囲外)。その状態で MIDI キーボードを弾いても
    // ライブ MIDI drain の synth 参照が空振りして鳴らない (ユーザー報告 2026-07)。停止中に
    // ターゲットの synth が未用意なら、ここで再構築して用意する (次の play() を待たない)。
    if (trackIdx < 0 || playing.load()) return;

    bool ready = false;
    {
        std::shared_ptr<PlaybackSnapshot> snap;
        { const juce::SpinLock::ScopedLockType l(snapshotLock); snap = activeSnapshot; }
        // 同じ index でも、並べ替えやトラックの途中追加の後は別のトラックを指していることがある
        // (停止中は再構築しないため)。index に載っているトラックが今のものと一致する時だけ準備済み
        if (snap && trackIdx < (int) snap->synths.size() && snap->synths[(size_t) trackIdx])
            for (const auto& mp : snap->midi)
                if (mp.trackIdx == trackIdx)
                {
                    ready = (mp.track == tm.getTrack(trackIdx));
                    break;
                }
    }
    if (!ready)
        preparePlayback(tm);   // message thread 専用 (readerPool)。呼び出し側が保証する
}

void AudioEngine::refreshGainEnvelopes()
{
    std::shared_ptr<PlaybackSnapshot> snap;
    { const juce::SpinLock::ScopedLockType l(snapshotLock); snap = activeSnapshot; }
    for (auto& pc : snap->clips)
    {
        if (pc.sourceClip == nullptr || pc.envelope == nullptr) continue;
        const auto& now = pc.sourceClip->getGainPoints();
        const auto& shown = *pc.envelope->kept.back();
        const bool same = now.size() == shown.size()
            && std::equal(now.begin(), now.end(), shown.begin(),
                          [](const GainPoint& a, const GainPoint& b) { return a.time == b.time && a.dB == b.dB; });
        if (! same) pc.envelope->publish(now);
    }
}

void AudioEngine::renderClip(PlaybackClip& pc, juce::AudioBuffer<float>& output,
                              juce::AudioBuffer<float>& scratch,
                              double posStart, int numSamples, bool preFader, bool allowStreaming)
{
    // パンチイン中: 録音先トラック (recArmed) の古いクリップだけをミュート。
    // 他のトラック (インストなど) はそのまま再生を続ける。
    double effectiveClipEnd = pc.clipEnd;
    if (isRecordingActive.load()
        && pc.sourceTrack != nullptr
        && pc.sourceTrack->isRecArmed())
    {
        double recStart = recordingStartSecs.load();
        if (effectiveClipEnd > recStart)
            effectiveClipEnd = recStart;
    }

    if (!pc.reader) return;

    // 位置はすべて整数サンプルに直してから計算する。秒のまま掛け戻して端数を切り捨てると、
    // 浮動小数の誤差で境界のたびに 1 サンプルの重複/抜けが出る (2026-12)。丸めの境目を 0.5 から
    // わずかにずらし、拍の位置などで端数がちょうど 0.5 になっても誤差で行き来しないようにする
    const double sr = currentSampleRate;
    auto toSample = [sr](double secs) { return (juce::int64) std::floor(secs * sr + 0.501); };
    const juce::int64 blockStart = toSample(posStart);
    const juce::int64 clipStartS = toSample(pc.clipStart);
    const juce::int64 clipEndS   = toSample(effectiveClipEnd);

    // 出力バッファへの書き込み開始オフセット（クリップが途中から始まる場合）と
    // 読み取るサンプル数（クリップ末端でクランプ）
    const int bufOffset = (int) juce::jlimit((juce::int64) 0, (juce::int64) numSamples, clipStartS - blockStart);
    const int nRead = (int) juce::jmin((juce::int64) (numSamples - bufOffset),
                                       clipEndS - (blockStart + bufOffset));
    if (nRead <= 0) return;

    // ファイル内の読み取り開始位置。クリップ開始ではなく「ファイル先頭のタイムライン位置」から
    // 数えるので、分割したクリップ同士も継ぎ目で 1 サンプルもずれない
    const double playPosInClip = juce::jmax(0.0, posStart - pc.clipStart);
    const juce::int64 fileSample = std::abs(pc.fileSampleRate - sr) < 0.5
        ? juce::jmax((juce::int64) 0, blockStart + bufOffset + toSample(pc.fileOffset - pc.clipStart))
        : (juce::int64) std::floor((pc.fileOffset + playPosInClip) * pc.fileSampleRate + 0.501);

    // 一時バッファに読み取り。チャンネル数は 2 にクランプする (read の useLeft/useRight
    // 経路は L/R しか使わない)。事前確保 (audioDeviceAboutToStart) は 2ch × バッファ長なので、
    // クランプしないと多チャンネル WAV で audio thread 上の再確保が起きる
    scratch.setSize(juce::jmin(2, (int)pc.reader->numChannels), nRead, false, false, true);
    scratch.clear();
    // ディスクストリーミング: ボイスがあれば先読みリングから (ヒット時 audio スレッドの I/O ゼロ)、
    // 無ければ / OFF なら従来どおり reader を直接同期読み。ボイスのミスもボイス内部で同期読みする
    // ので、いずれの経路でも結果はビット同一 (FileStreamVoiceTests で担保)。
    if (allowStreaming && pc.voice != nullptr && diskStreamingEnabled.load(std::memory_order_relaxed))
        pc.voice->read(scratch, 0, nRead, fileSample);
    else
        pc.reader->read(&scratch, 0, nRead, fileSample, true, true);

    // フェードイン／アウト適用。ブロックがフェード範囲と重なる時だけサンプルループを回す。
    // パンチインで effectiveClipEnd が recStart まで詰められた時 (#M4) も「覆われて切られた」のと同じ扱い:
    // フェードは元の端を基準にした形のまま、パンチ点には短いフェードだけを足す。
    // 位置計算は double で行う (#L5)。float だと長尺クリップ (20-30分) の末尾付近で
    // ULP が invSR を上回り、フェードアウトのゲインランプが階段状になりジッパーノイズが出る。
    const double clipDuration = effectiveClipEnd - pc.clipStart;
    ClipFades fades;
    fades.fadeIn     = (double) pc.fadeInSecs;
    fades.fadeOut    = (double) pc.fadeOutSecs;
    fades.skippedIn  = pc.skippedLeft;
    fades.skippedOut = pc.skippedRight + (pc.clipEnd - effectiveClipEnd);
    fades.cutLeft    = pc.cutLeft;
    fades.cutRight   = pc.cutRight || effectiveClipEnd < pc.clipEnd - 1.0e-9;
    if (pc.sourceClip != nullptr)
    {
        fades.inCurve  = pc.sourceClip->getFadeInCurve();
        fades.outCurve = pc.sourceClip->getFadeOutCurve();
    }
    if (fades.touches(playPosInClip, playPosInClip + (double) nRead / currentSampleRate, clipDuration))
    {
        const double invSR = 1.0 / currentSampleRate;
        const int    numCh = scratch.getNumChannels();
        float* const* w = scratch.getArrayOfWritePointers();
        double posInClip = playPosInClip;
        for (int i = 0; i < nRead; ++i)
        {
            const float fadeGain = fades.gainAt(posInClip, clipDuration);
            for (int ch = 0; ch < numCh; ++ch) w[ch][i] *= fadeGain;
            posInClip += invSR;
        }
    }

    // ゲイン適用（クリップゲイン・トラックVol/Panはライブ参照 → 再生中の調整も反映）
    float liveClipGain  = pc.sourceClip  ? pc.sourceClip->getGain()                        : 1.0f;
    // Pre-fader はトラック Vol/Pan を無視（クリップゲインのみ・センター固定）するため、
    // その場合は decibelsToGain (pow) や getPan の読み出しを行わない。
    float liveTrackGain;
    float liveTrackPan;
    if (preFader)
    {
        liveTrackGain = 1.0f;
        liveTrackPan  = 0.0f;
    }
    else
    {
        liveTrackGain = pc.sourceTrack ? juce::Decibels::decibelsToGain(pc.sourceTrack->getVolume()) : pc.trackGain;
        liveTrackPan  = pc.sourceTrack ? pc.sourceTrack->getPan()                                    : 0.0f;
    }
    float baseGain      = liveTrackGain * liveClipGain;

    const auto [panL, panR] = balancePan(liveTrackPan);

    // エンベロープがある場合: ブロックの開始/終端でのdBから線形ランプ
    const auto* env = pc.envelope != nullptr ? pc.envelope->current.load(std::memory_order_acquire) : nullptr;
    if (env != nullptr && ! env->empty())
    {
        double clipPlayStartT = juce::jmax(0.0, posStart - pc.clipStart) + pc.skippedLeft;
        double clipPlayEndT   = clipPlayStartT + (double)nRead / currentSampleRate;
        float envDBStart      = AudioClip::envelopeDBAt(*env, clipPlayStartT);
        float envDBEnd        = AudioClip::envelopeDBAt(*env, clipPlayEndT);
        float envGainStart    = juce::Decibels::decibelsToGain(envDBStart, -60.0f);
        float envGainEnd      = juce::Decibels::decibelsToGain(envDBEnd, -60.0f);

        // scratch 自身にゲインランプを適用してミックス
        scratch.applyGainRamp(0, nRead, baseGain * envGainStart, baseGain * envGainEnd);

        const int numOutCh = output.getNumChannels();
        for (int ch = 0; ch < numOutCh; ++ch)
        {
            int srcCh = juce::jmin(ch, scratch.getNumChannels() - 1);
            float chPan = (numOutCh >= 2) ? (ch == 0 ? panL : panR) : 1.0f;
            output.addFrom(ch, bufOffset, scratch, srcCh, 0, nRead, chPan);
        }
    }
    else
    {
        const int numOutCh = output.getNumChannels();
        for (int ch = 0; ch < numOutCh; ++ch)
        {
            int srcCh = juce::jmin(ch, scratch.getNumChannels() - 1);
            float chPan = (numOutCh >= 2) ? (ch == 0 ? panL : panR) : 1.0f;
            output.addFrom(ch, bufOffset, scratch, srcCh, 0, nRead, baseGain * chPan);
        }
    }
}

std::shared_ptr<AudioEngine::PlaybackSnapshot> AudioEngine::grabSnapshot()
{
    const juce::SpinLock::ScopedLockType l(snapshotLock);
    return activeSnapshot;
}

std::shared_ptr<const AppSettings> AudioEngine::grabAppSettings()
{
    const juce::SpinLock::ScopedLockType l(appSettingsLock);
    return activeAppSettings;
}

Track* AudioEngine::PlaybackSnapshot::folderOf(int trackIdx) const noexcept
{
    return trackIdx >= 0 && trackIdx < (int) folderOfTrack.size() ? folderOfTrack[(size_t) trackIdx] : nullptr;
}

ExternalClipRenderer* AudioEngine::PlaybackSnapshot::rendererOf(int trackIdx) const noexcept
{
    return trackIdx >= 0 && trackIdx < (int) clipRenderers.size() ? clipRenderers[(size_t) trackIdx].get() : nullptr;
}

AudioEngine::PlaybackSnapshot::FolderBus* AudioEngine::PlaybackSnapshot::busOf(int trackIdx) noexcept
{
    const int bus = trackIdx >= 0 && trackIdx < (int) folderBusOfTrack.size() ? folderBusOfTrack[(size_t) trackIdx] : -1;
    return bus >= 0 ? &folderBuses[(size_t) bus] : nullptr;
}

InternalSynth* AudioEngine::PlaybackSnapshot::synthOf(int trackIdx) const noexcept
{
    return trackIdx >= 0 && trackIdx < (int) synths.size() ? synths[(size_t) trackIdx].get() : nullptr;
}

const AudioEngine::MidiPlayback* AudioEngine::PlaybackSnapshot::midiOf(int trackIdx) const noexcept
{
    if (trackIdx >= 0)
        for (const auto& mp : midi)
            if (mp.trackIdx == trackIdx) return &mp;
    return nullptr;
}

bool AudioEngine::PlaybackSnapshot::hasBuffer(int trackIdx) const noexcept
{
    return trackIdx >= 0 && trackIdx < (int) trackBuffers.size() && trackIdx < (int) clipScratch.size();
}

// トラックの作業用バッファを空にして返す (大きさは作る時に確保してあるので、ここでは確保しない)
juce::AudioBuffer<float>& AudioEngine::PlaybackSnapshot::silentBuffer(int trackIdx, int numSamples)
{
    auto& buf = trackBuffers[(size_t) trackIdx];
    buf.setSize(2, numSamples, false, false, true);
    buf.clear();
    return buf;
}

// 音声 / MIDI / CLICK / フォルダのどれかがソロか。CLICK とフォルダは clipTracks に出ないので別に見る
bool AudioEngine::PlaybackSnapshot::anySoloed() const noexcept
{
    const auto soloed = [](const Track* t) { return t != nullptr && t->isSoloed(); };
    for (const auto& tp : clipTracks)  if (soloed(tp.second)) return true;
    for (const auto& mp : midi)        if (soloed(mp.track))  return true;
    for (const auto& fb : folderBuses) if (soloed(fb.track))  return true;
    return soloed(clickTrack);
}

// クリップが無く、シンセも INS も使っていない MIDI トラック (処理しても何も鳴らない)
bool AudioEngine::MidiPlayback::isSilent() const
{
    return events.empty() && ! track->isSynthEnabled() && track->getPluginChain().getActivePluginCountAtomic() == 0;
}

// トラックのクリップの音を buf へ足す。ARA が鳴らすクリップは再生役 (rendererOf) が描くので飛ばす
void AudioEngine::renderTrackClips(PlaybackSnapshot& snap, int trackIdx, juce::AudioBuffer<float>& buf,
                                   juce::AudioBuffer<float>& scratch, double posStart, int numSamples, bool allowStreaming)
{
    if (trackIdx < 0 || trackIdx >= (int) snap.clipsByTrack.size()) return;
    for (const int ci : snap.clipsByTrack[(size_t) trackIdx])
        if (auto& clip = snap.clips[(size_t) ci]; ! clip.externallyRendered)
            renderClip(clip, buf, scratch, posStart, numSamples, /*preFader*/ true, allowStreaming);
}

// 合成したクリック (左だけに入っている) を両 ch に広げ、CLICK トラックの INS と遅延補正を通す
void AudioEngine::finishClick(Track* click, juce::AudioBuffer<float>& buf, juce::MidiBuffer& midi,
                              EnginePlayHead* head, TrackDelay& delay, int numSamples)
{
    buf.copyFrom(1, 0, buf, 0, 0, numSamples);
    if (click != nullptr) runInserts(click->getPluginChain(), buf, midi, head);
    applyDelayLine(delay, buf, numSamples);
}

void AudioEngine::audioDeviceAboutToStart(juce::AudioIODevice* device)
{
    currentSampleRate = device->getCurrentSampleRate();
    currentBufferSize = device->getCurrentBufferSizeSamples();
    // SR / buffer size が変わったら VU 係数を必ず再計算させる
    vuCoefForSamples = -1;

    // 録音レイテンシ補正用: デバイス報告の入出力レイテンシ合計を公開する
    if (currentSampleRate > 0.0)
    {
        deviceRoundTripSecs.store((device->getInputLatencyInSamples()
                                   + device->getOutputLatencyInSamples())
                                  / currentSampleRate);
        // MIDI 録音のタイムスタンプ補正用: 出力レイテンシ単体も公開する
        // (演奏者は「聞こえた音」= エンジン位置より出力レイテンシ分過去に合わせて弾く)
        deviceOutputLatencySecs.store(device->getOutputLatencyInSamples() / currentSampleRate);
    }
    mixer.prepareToPlay(currentBufferSize, currentSampleRate);
    workBuffer.setSize(2, currentBufferSize);
    // 停止中シンセプレビュー用に十分なサイズで先に確保 (audio thread での realloc を回避)
    const int previewCh = juce::jmax(2, device->getActiveOutputChannels().countNumberOfSetBits());
    previewBuf.setSize(previewCh, currentBufferSize);
    // ライブ MIDI の drain 先も先に確保 (最初の和音/キュー溢れ時の audio thread realloc を回避)
    liveMidiScratch.ensureSize(4096);
    // クリップ読み出し用スクラッチは PlaybackSnapshot::clipScratch (トラック単位) に移行した
    // (マルチコア描画でワーカーが並列に renderClip を呼んでも競合しないように)。確保は
    // preparePlayback で行う。これにより mono→stereo 切替時の renderClip 内 setSize も容量内に収まる。

    // モニター返し用リバーブはデバイス開始時に準備する (再生 preparePlayback に依存せず、
    // 停止中の入力モニターだけでも返しにリバーブを掛けられるようにするため)。
    prepareReverb(monitorReverbBus, currentSampleRate);
    monitorReverbBuf.setSize(2, currentBufferSize, false, true, true);

    // モニター FX 経由用スクラッチ。audio thread でのヒープ確保を避けるため先に確保。
    // (モニタ対象トラックのチェーン自体の prepare は下のトラックチェーン再 prepare ループが担う)
    monitorChainBuf.setSize(2, currentBufferSize, false, true, true);

    // 再生用の簡易リバーブ送りバスもデバイス開始時に準備する (preparePlayback から移動)。
    // これにより preparePlayback は audio thread と共有する masterReverbBus/reverbSend を
    // 触らずに済み、スナップショットを lock-free に公開できる。aboutToStart はコールバック
    // 再開前に呼ばれるため audio thread とは競合しない。
    prepareReverb(masterReverbBus, currentSampleRate);
    reverbSend.buf.setSize(2, currentBufferSize, false, true, true);

    // メトロノーム合成 → CLICK トラック INS チェーン用スクラッチ (audio thread でのヒープ確保回避)。
    clickBuf.setSize(2, currentBufferSize, false, true, true);

    // 配信ミラー出力: デバイス再起動 (SR 変更含む) でソース SR を更新し、reader に溜め直しを
    // 指示する。aboutToStart はコールバック再開前なので writer (audio thread) とは競合しない。
    {
        const juce::SpinLock::ScopedLockType l(mirrorRingLock);
        if (activeMirrorRing != nullptr)
            activeMirrorRing->reset(currentSampleRate);
    }

    // アプリ音声取り込み用スクラッチ (audio thread でのヒープ確保回避)。リング自体は触らない
    // (ソース SR はキャプチャ側のもので、エンジンのデバイス再起動では変わらない。reader の
    // SR 変換は毎ブロック dstRate = currentSampleRate を読むので勝手に追従する)。
    appCapScratchL.assign((size_t) currentBufferSize, 0.0f);
    appCapScratchR.assign((size_t) currentBufferSize, 0.0f);

    // audio callback のアクティブトラック収集スクラッチを事前確保 (毎ブロックの再確保回避)。
    // clear() で長さ 0 に戻しても容量は保たれるため、以後 push_back で再確保が起きない。
    activeTrackIdxScratch.reserve((size_t) kMaxTracksMeters);
    activeTracksScratch.reserve((size_t) kMaxTracksMeters);

    // オーディオのマルチコア用ワーカーを起動 (コールバック再開前なので audio thread と競合しない)。
    // 既定はコア数-2 (audio スレッド本体 + システム/UI に各 1 つ残す)。テストは固定数で上書きできる。
    {
        const int autoN = juce::jmax(0, juce::SystemStats::getNumCpus() - 2);
        workerPool.start(forcedWorkerCount >= 0 ? forcedWorkerCount : autoN);
    }

    // デバイス変更で SR / blockSize が変わった場合、全プラグインチェーンを新しい
    // 設定で prepareToPlay し直す。これをしないとプラグインが旧 SR/blockSize のまま
    // 動作し続け、特に blockSize が大きくなったときに想定外のサンプル数を受け取って
    // 落ちるプラグインがある。aboutToStart はコールバック再開前に呼ばれるため、
    // ここでチェーンを触っても audio thread とは競合しない。
    if (currentSampleRate > 0.0 && currentBufferSize > 0)
    {
        masterChain->prepareToPlay(currentSampleRate, currentBufferSize);
        if (lastTrackManager != nullptr)
            for (int ti = 0; ti < lastTrackManager->getTrackCount(); ++ti)
                if (auto* tr = lastTrackManager->getTrack(ti))
                    tr->getPluginChain().prepareToPlay(currentSampleRate, currentBufferSize);
        // 再生バッファ (reader / 内蔵シンセ / PDC) の再構築は次の play() で行わせる。
        playbackDirty.store(true);

        // **再生中**のデバイス再起動 (Audio Settings のバッファサイズ/SR 変更等) は次の play() を
        // 待たず今すぐ再構築する。スナップショットの trackBuffers/clipScratch/trackDelays は
        // preparePlayback 時の blockSize で確保されており、旧サイズのまま大きい numSamples を
        // 受けると PDC の遅延ライン (applyDelayLine) が範囲外書き込み = ヒープ破壊になっていた
        // (実クラッシュ id46。applyDelayLine 側にもチャンクガードあり)。aboutToStart は
        // コールバック再開前なので audio thread と競合しない。preparePlayback は message thread
        // 専用 (readerPool) のため、外部要因のデバイス再起動が背景スレッドで来た場合 (Mac の
        // デバイス構成変更等) は呼ばず dirty のまま残す (その間はチャンクガードが破壊を防ぎ、
        // 次の play() / 編集で再構築される)。
        if (playing.load() && lastTrackManager != nullptr
            && juce::MessageManager::getInstanceWithoutCreating() != nullptr
            && juce::MessageManager::getInstanceWithoutCreating()->isThisTheMessageThread())
            preparePlayback(*lastTrackManager);
    }
}

void AudioEngine::audioDeviceStopped()
{
    workerPool.stop();   // audio コールバックはもう来ない → ワーカーも止める
    mixer.releaseResources();
    workBuffer.setSize(0, 0);
    previewBuf.setSize(0, 0);
}

void AudioEngine::beginRealtimeCapture(int totalSamples)
{
    const juce::ScopedLock sl(captureLock);
    captureBuffer.setSize(2, juce::jmax(1, totalSamples), false, true, true);
    captureBuffer.clear();
    captureTotalSamples.store(totalSamples);
    captureWritePos.store(0);
    captureActive.store(true);
}

void AudioEngine::endRealtimeCapture()
{
    captureActive.store(false);
    const juce::ScopedLock sl(captureLock);
    captureWritePos.store(0);
    captureTotalSamples.store(0);
    captureBuffer.setSize(0, 0);
}

void AudioEngine::copyRealtimeCaptureTo(juce::AudioBuffer<float>& dst) const
{
    const juce::ScopedLock sl(captureLock);
    const int total = captureTotalSamples.load();
    dst.setSize(2, total, false, true, true);
    dst.clear();
    const int written = juce::jmin(captureWritePos.load(), total);
    if (written <= 0) return;
    for (int ch = 0; ch < 2 && ch < captureBuffer.getNumChannels(); ++ch)
        dst.copyFrom(ch, 0, captureBuffer, ch, 0, written);
}

void AudioEngine::fillPlayHead(EnginePlayHead& ph, double posSecs, double sr,
                               const AppSettings& cfg, bool isPlaying, bool isRecording,
                               bool looping, double loopStartSec, double loopEndSec)
{
    const double bpm = cfg.bpmAtTime(posSecs);
    const double ppq = cfg.beatsAtTime(posSecs);   // 1 拍 = 四分音符なので拍数 = ppq
    int bar1 = 1, beat1 = 1;
    cfg.barAndBeatAtTime(posSecs, bar1, beat1);
    // 小節頭の ppq = floor(ppq) (= 完了拍数) − 現在小節内の拍数 (beat1-1)
    const double ppqBarStart = std::floor(ppq + TempoMap::kBeatTouch) - (double)(beat1 - 1);
    int tsNum = 4, tsDen = 4;
    cfg.getMeterAtBar(bar1, tsNum, tsDen);

    const double loopStartPpq = looping ? cfg.beatsAtTime(loopStartSec) : 0.0;
    const double loopEndPpq   = looping ? cfg.beatsAtTime(loopEndSec)   : 0.0;
    const juce::int64 samples = (juce::int64) std::llround(posSecs * sr);

    ph.update(samples, posSecs, bpm, ppq, ppqBarStart,
              tsNum, tsDen, isPlaying, isRecording,
              looping, loopStartPpq, loopEndPpq);
}

ClickSynth::Block AudioEngine::clickBlockAt(double posSecs, const AppSettings* cfg) const
{
    // テンポはブロック単位で評価する。途中のテンポ変更があれば拍数を積分、無ければ単純な積
    const bool tempoMap = cfg != nullptr && ! cfg->bpmChanges.empty();
    ClickSynth::Block b;
    b.posSecs     = posSecs;
    b.beatsPerSec = (tempoMap ? cfg->bpmAtTime(posSecs) : metronomeBpm.load()) / 60.0;
    b.beats       = tempoMap ? cfg->beatsAtTime(posSecs) : posSecs * b.beatsPerSec;
    b.rateMul     = juce::jmax(0.01f, metronomeRateMul.load());
    b.beatsPerBar = juce::jmax(1, metronomeBeatsPerBar.load());
    b.sound       = metronomeSound.load();
    b.accent      = metronomeAccent.load();
    b.settings    = cfg;
    return b;
}
