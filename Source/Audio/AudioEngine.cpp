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
#include "../RacePoint.h"
#include <cmath>
#include <unordered_map>
#include <utility>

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

// ── 音の処理に渡したものの片付け ─────────────────────────────────────
// 差し替えて不要になったものは退役リストに置き、audio thread が手放してから (use_count()==1) 解放する。
// 解放するのは必ず audio thread 以外。リストは画面と書き出しのスレッドから触るので reclaimLock で守る
template <typename T>
bool AudioEngine::sweepRetired(std::vector<std::shared_ptr<T>>& retired)
{
    const juce::ScopedLock r(reclaimLock);
    retired.erase(std::remove_if(retired.begin(), retired.end(),
                                 [](const std::shared_ptr<T>& c) { return c.use_count() == 1; }),
                  retired.end());
    return retired.empty();
}

// 差し替え前のものを audio thread が全部手放すまで待つ。戻った後は、そこから指していたもの (トラック・
// プラグイン・録音ファイル) を消してよい。直前の 1 つだけを待つのでは足りない: 差し替えが 1 ブロックの間に
// 2 回続くと、音の処理はまだ 2 つ前のものを使っている。
// 普通は 1 ブロックで済む。機器やプラグインが固まっている時に画面まで固まらないよう、2 秒で打ち切る
template <typename T>
void AudioEngine::waitUntilUnused(std::vector<std::shared_ptr<T>>& retired)
{
    const auto deadline = juce::Time::getMillisecondCounter() + 2000;
    for (int i = 0; ! sweepRetired(retired); ++i)
    {
        if ((juce::int32) (juce::Time::getMillisecondCounter() - deadline) > 0)
        {
            DBG("AudioEngine: the audio thread did not let go (stalled?)");
            jassertfalse;
            return;
        }
        if (i < 50) juce::Thread::yield(); else juce::Thread::sleep(1);
    }
}

// shared を next に差し替えて、前のものを退役リストへ移す
template <typename T>
void AudioEngine::replaceShared(juce::SpinLock& lock, std::shared_ptr<T>& shared, std::shared_ptr<T> next,
                                std::vector<std::shared_ptr<T>>& retired)
{
    std::shared_ptr<T> old;
    {
        const juce::SpinLock::ScopedLockType l(lock);
        old = std::exchange(shared, std::move(next));
    }
    UTAWAVE_RACE_POINT("engine.published");
    const juce::ScopedLock r(reclaimLock);
    if (old != nullptr) retired.push_back(std::move(old));
}

// 録音の書き込み先。drain = 呼び出し側がこの後ファイルを閉じる
void AudioEngine::publishRecConfig(std::shared_ptr<const RecordingConfig> next, bool drain)
{
    replaceShared(recConfigLock, activeRecConfig, std::move(next), retiredRecConfigs);
    if (drain) waitUntilUnused(retiredRecConfigs); else sweepRetired(retiredRecConfigs);
}

// モニターの返し。drain = 呼び出し側がこの後トラック (= INS) を消す
void AudioEngine::publishMonConfig(std::shared_ptr<const MonitorConfig> next, bool drain)
{
    replaceShared(monConfigLock, activeMonConfig, std::move(next), retiredMonConfigs);
    if (drain) waitUntilUnused(retiredMonConfigs); else sweepRetired(retiredMonConfigs);
}

// ── 配信ミラー出力リングの公開 ──
// monConfig 等と違い drain (audio が手放すまで待つ) はしない: リングは呼び出し側
// (StreamMirrorOutput) も shared_ptr で所有するため use_count で「audio だけが残り」を
// 判定できず、また shared_ptr 所有そのものが UAF を防ぐ。退役リストが解放まで保持する
// ことで「audio thread が最後の所有者になって解放する」ことだけを防ぐ (回収は次の公開
// またはエンジン破棄時の message thread)。
void AudioEngine::publishMirrorRing(std::shared_ptr<StreamMirrorRing> next)
{
    replaceShared(mirrorRingLock, activeMirrorRing, std::move(next), retiredMirrorRings);
    sweepRetired(retiredMirrorRings);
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
    replaceShared(appCaptureRingLock, activeAppCapVoices, std::move(next), retiredAppCapVoices);
    sweepRetired(retiredAppCapVoices);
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
    replaceShared(appSettingsLock, activeAppSettings, std::make_shared<const AppSettings>(s), retiredAppSettings);
    sweepRetired(retiredAppSettings);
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
    replaceShared(snapshotLock, activeSnapshot, std::move(next), retiredSnapshots);
    playbackGen.fetch_add(1, std::memory_order_relaxed);  // つなぎ目の処理を audio thread に頼む
    sweepRetired(retiredSnapshots);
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

    // この後に呼び出し側がクリップやトラックを消しても、audio thread が古い一覧から読まないように待つ
    publishSnapshot(std::move(cleared));
    old.reset();
    waitUntilUnused(retiredSnapshots);

    // モニター FX チェーンも空にして drain する。この後に呼び出し側が Track (= その PluginChain) を
    // 破棄しても、audio thread が旧 config 経由でチェーンを叩かないことを保証する (UAF バリア)。
    publishMonConfig(std::make_shared<MonitorConfig>(), /*drain=*/ true);

    // アプリケーショントラックの voice 集合も空にして drain する (voice の chain = Track 所有の
    // UAF バリア)。voice/リング自体は MainComponent が所有し続け、次の AppTrackCaptures::sync
    // tick が現存トラックから再公開する (その間の取り込み音は ~50ms 途切れるだけ)
    publishAppCaptureVoices(nullptr);
    waitUntilUnused(retiredAppCapVoices);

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

// 録音中のトラックに元からあったクリップは、録音の始まった所から先を鳴らさない (ほかのトラックはそのまま)
double AudioEngine::audibleEndOf(const PlaybackClip& pc) const
{
    const bool recordedOver = isRecordingActive.load() && pc.sourceTrack != nullptr && pc.sourceTrack->isRecArmed();
    return recordedOver ? juce::jmin(pc.clipEnd, recordingStartSecs.load()) : pc.clipEnd;
}

// 位置はすべて整数サンプルに直してから計算する。秒のまま掛け戻して端数を切り捨てると、浮動小数の誤差で
// 境界のたびに 1 サンプルの重複 / 抜けが出る。丸めの境目を 0.5 からわずかにずらし、拍の位置などで端数が
// ちょうど 0.5 になっても誤差で行き来しないようにする
static juce::int64 toSample(double secs, double sampleRate) { return (juce::int64) std::floor(secs * sampleRate + 0.501); }

// 1 クリップの、このブロックに掛かる部分を output に足す (クリップの音量とフェードまで。トラックの音量は後で掛ける)
void AudioEngine::renderClip(const PlaybackClip& pc, juce::AudioBuffer<float>& output, juce::AudioBuffer<float>& scratch,
                             double posStart, int numSamples, bool allowStreaming)
{
    if (pc.reader == nullptr) return;
    const double sr  = currentSampleRate;
    const double end = audibleEndOf(pc);

    const auto blockStart = toSample(posStart, sr);
    const int  offset = (int) juce::jlimit<juce::int64>(0, numSamples, toSample(pc.clipStart, sr) - blockStart);
    const int  length = (int) juce::jmin<juce::int64>(numSamples - offset, toSample(end, sr) - (blockStart + offset));
    if (length <= 0) return;
    const double posInClip = juce::jmax(0.0, posStart - pc.clipStart);

    // ファイルの中の位置は、クリップの始まりではなく「ファイルの先頭が曲のどこに当たるか」から数える。
    // こうすると、分割したクリップ同士も継ぎ目で 1 サンプルもずれない
    const auto fileSample = std::abs(pc.fileSampleRate - sr) < 0.5
        ? juce::jmax<juce::int64>(0, blockStart + offset + toSample(pc.fileOffset - pc.clipStart, sr))
        : toSample(pc.fileOffset + posInClip, pc.fileSampleRate);

    // 2 チャンネルまでしか使わない。前もって確保した大きさに収まるので、ここでは確保が起きない
    scratch.setSize(juce::jmin(2, (int) pc.reader->numChannels), length, false, false, true);
    scratch.clear();
    if (allowStreaming && pc.voice != nullptr && diskStreamingEnabled.load(std::memory_order_relaxed))
        pc.voice->read(scratch, 0, length, fileSample);
    else
        pc.reader->read(&scratch, 0, length, fileSample, true, true);

    applyClipFades(pc, scratch, length, posInClip, end);

    float gain = pc.sourceClip != nullptr ? pc.sourceClip->getGain() : 1.0f;   // 再生中に動かしても、すぐ効く
    const auto* env = pc.envelope != nullptr ? pc.envelope->current.load(std::memory_order_acquire) : nullptr;
    if (env != nullptr && ! env->empty())
    {
        const double from = posInClip + pc.skippedLeft;
        const auto gainAt = [&](double t) { return gain * juce::Decibels::decibelsToGain(AudioClip::envelopeDBAt(*env, t), -60.0f); };
        scratch.applyGainRamp(0, length, gainAt(from), gainAt(from + (double) length / sr));
        gain = 1.0f;
    }
    for (int ch = 0; ch < output.getNumChannels(); ++ch)
        output.addFrom(ch, offset, scratch, juce::jmin(ch, scratch.getNumChannels() - 1), 0, length, gain);
}

// フェードに掛かっている時だけ、1 サンプルずつ音量を掛ける。録音で途中から消える時は「手前のクリップに
// 覆われて切られた」のと同じ扱い: フェードは元の端を基準にした形のまま、切れ目に短いフェードだけを足す。
// 位置は double で計算する (float だと、20 分を超えるクリップの終わりで音量が階段状になりノイズが出る)
void AudioEngine::applyClipFades(const PlaybackClip& pc, juce::AudioBuffer<float>& audio, int numSamples, double posInClip, double end)
{
    ClipFades fades;
    fades.fadeIn     = (double) pc.fadeInSecs;
    fades.fadeOut    = (double) pc.fadeOutSecs;
    fades.skippedIn  = pc.skippedLeft;
    fades.skippedOut = pc.skippedRight + (pc.clipEnd - end);
    fades.cutLeft    = pc.cutLeft;
    fades.cutRight   = pc.cutRight || end < pc.clipEnd - 1.0e-9;
    if (pc.sourceClip != nullptr)
    {
        fades.inCurve  = pc.sourceClip->getFadeInCurve();
        fades.outCurve = pc.sourceClip->getFadeOutCurve();
    }
    const double duration = end - pc.clipStart, step = 1.0 / currentSampleRate;
    if (! fades.touches(posInClip, posInClip + (double) numSamples / currentSampleRate, duration)) return;

    float* const* channels = audio.getArrayOfWritePointers();
    for (int i = 0; i < numSamples; ++i, posInClip += step)
    {
        const float g = fades.gainAt(posInClip, duration);
        for (int ch = 0; ch < audio.getNumChannels(); ++ch) channels[ch][i] *= g;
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
            renderClip(clip, buf, scratch, posStart, numSamples, allowStreaming);
}

// 合成したクリック (左だけに入っている) を両 ch に広げ、CLICK トラックの INS と遅延補正を通す
void AudioEngine::finishClick(Track* click, juce::AudioBuffer<float>& buf, juce::MidiBuffer& midi,
                              EnginePlayHead* head, TrackDelay& delay, int numSamples)
{
    buf.copyFrom(1, 0, buf, 0, 0, numSamples);
    if (click != nullptr) runInserts(click->getPluginChain(), buf, midi, head);
    applyDelayLine(delay, buf, numSamples);
}

// 音の機器が動き出す直前。まだコールバックは来ないので、audio thread と共有するものをここで用意してよい
void AudioEngine::audioDeviceAboutToStart(juce::AudioIODevice* device)
{
    currentSampleRate = device->getCurrentSampleRate();
    currentBufferSize = device->getCurrentBufferSizeSamples();
    vuCoefForSamples  = -1;   // レートやブロックの長さが変わったら計算し直す

    if (currentSampleRate > 0.0)
    {
        // 往復の遅れは録音の位置の補正に、出力だけの遅れは MIDI 録音の時刻に使う (演奏者は「聞こえた音」に
        // 合わせて弾くので、エンジンの位置より出力の遅れの分だけ過去になる)
        const int in = device->getInputLatencyInSamples(), out = device->getOutputLatencyInSamples();
        deviceRoundTripSecs.store((in + out) / currentSampleRate);
        deviceOutputLatencySecs.store(out / currentSampleRate);
    }
    prepareScratch(juce::jmax(2, device->getActiveOutputChannels().countNumberOfSetBits()));
    prepareReverb(monitorReverbBus, currentSampleRate);   // 停止中の入力モニターにも掛けるので、再生の準備とは別にここで
    prepareReverb(masterReverbBus,  currentSampleRate);
    {
        // 配信ミラー: レートが変わったことを伝え、溜め直させる (アプリの音の取り込みは、読む側が毎回合わせる)
        const juce::SpinLock::ScopedLockType l(mirrorRingLock);
        if (activeMirrorRing != nullptr) activeMirrorRing->reset(currentSampleRate);
    }
    // 音の処理を分けるスレッド。音の本体と画面に 1 つずつ残す
    workerPool.start(forcedWorkerCount >= 0 ? forcedWorkerCount : juce::jmax(0, juce::SystemStats::getNumCpus() - 2));

    if (currentSampleRate > 0.0 && currentBufferSize > 0) prepareForNewDevice();
}

// 音の処理の途中でメモリの確保が起きないよう、使う分を先に取っておく
void AudioEngine::prepareScratch(int outputChannels)
{
    const int n = currentBufferSize;
    workBuffer.setSize(2, n);
    previewBuf.setSize(outputChannels, n);
    for (auto* b : { &monitorReverbBuf, &monitorChainBuf, &reverbSend.buf, &clickBuf })
        b->setSize(2, n, false, true, true);
    liveMidiScratch.ensureSize(4096);
    appCapScratchL.assign((size_t) n, 0.0f);
    appCapScratchR.assign((size_t) n, 0.0f);
    activeTrackIdxScratch.reserve((size_t) kMaxTracksMeters);
    activeTracksScratch.reserve((size_t) kMaxTracksMeters);
}

// プラグインと再生の準備を、新しいレートとブロックの長さでやり直す。古いまま動かすと、想定より長いブロックを
// 受け取って落ちるプラグインがあり、遅れを揃える処理も確保した範囲の外へ書いてしまう
void AudioEngine::prepareForNewDevice()
{
    masterChain->prepareToPlay(currentSampleRate, currentBufferSize);
    if (lastTrackManager != nullptr)
        for (int i = 0; i < lastTrackManager->getTrackCount(); ++i)
            if (auto* track = lastTrackManager->getTrack(i))
                track->getPluginChain().prepareToPlay(currentSampleRate, currentBufferSize);

    // 停止中なら、次に再生する時に作り直す。再生中は今すぐ。作り直しは message thread でしかできないので、
    // 別のスレッドから機器が動き直した時 (Mac の機器の構成の変更など) は、次の再生か編集まで待つ
    // (その間は applyDelayLine が範囲を守る)
    playbackDirty.store(true);
    const auto* mm = juce::MessageManager::getInstanceWithoutCreating();
    if (playing.load() && lastTrackManager != nullptr && mm != nullptr && mm->isThisTheMessageThread())
        preparePlayback(*lastTrackManager);
}

void AudioEngine::audioDeviceStopped()
{
    workerPool.stop();   // audio コールバックはもう来ない → ワーカーも止める
    workBuffer.setSize(0, 0);
    previewBuf.setSize(0, 0);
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
