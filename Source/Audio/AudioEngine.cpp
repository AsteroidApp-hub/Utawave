// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "AudioEngine.h"
#include "AudioDeviceSettings.h"
#include "EngineParts.h"
#include "../MIDI/InternalSynth.h"
#include "../Tracks/TrackManager.h"
#include "../VST/PluginChain.h"

AudioEngine::AudioEngine()
    : masterChain(std::make_unique<PluginChain>())
{
    formatManager.registerBasicFormats();
    masterChain->onLatencyChanged = [this] { invalidatePlayback(); };
}

AudioEngine::~AudioEngine() { shutdown(); }

void AudioEngine::initialise()
{
    if (const auto error = AudioDeviceSettings::initialise(deviceManager, 2, 2); error.isNotEmpty())
        DBG("AudioEngine init error: " << error);
    deviceManager.addAudioCallback(this);
}

// 呼び終えると音のスレッドは来ない。曲を指しているものも、ここで全部手放す
void AudioEngine::shutdown()
{
    deviceManager.removeAudioCallback(this);
    workerPool.stop();
    snapshot.reset(std::make_shared<PlaybackSnapshot>());
    builder.shutDown();
    deviceManager.closeAudioDevice();
}

// ── 再生 / 停止 ──────────────────────────────────────────────────────

void AudioEngine::play()
{
    if (playbackDirty.load() && lastTrackManager != nullptr) preparePlayback(*lastTrackManager);
    playing.store(true);
}

void AudioEngine::stop()
{
    playing.store(false);
    metronome.playbackStopped();
    liveMidi.stopAllNotes();
}

void AudioEngine::rewind()
{
    playing.store(false);
    currentPosition.store(0.0);
    liveMidi.stopAllNotes();
}

void AudioEngine::setLoopRange(double startSecs, double endSecs, bool active)
{
    loop.start.store(startSecs);
    loop.end.store(endSecs);
    loop.active.store(active);
}

// ── 曲の中身 ─────────────────────────────────────────────────────────

void AudioEngine::setAppSettings(const AppSettings& s)
{
    appSettings = s;
    songSettings.publish(std::make_shared<const AppSettings>(s));
}

void AudioEngine::publishSnapshot(std::shared_ptr<PlaybackSnapshot> next)
{
    snapshot.replace(std::move(next));
    playbackGen.fetch_add(1, std::memory_order_relaxed);
    snapshot.sweep();
}

// 前のスナップショットが指すクリップはまだ生きているので、手放すのを待たなくてよい。
// 空を挟まずに差し替えるので、再生中に編集しても、ほかのトラックは途切れない
void AudioEngine::preparePlayback(TrackManager& tm)
{
    lastTrackManager = &tm;
    playbackDirty.store(false);
    meters.setTrackCount(tm.getTrackCount());

    const PlaybackBuilder::Song song { tm, appSettings, *masterChain, currentSampleRate, currentBufferSize, diskStreamingEnabled.load(),
                                       snapshot.get(), [this](PluginChain& c) { c.onLatencyChanged = [this] { invalidatePlayback(); }; } };
    auto next = builder.build(song);
    if (next->clickTrack != nullptr) metronome.followFader(next->clickTrack->getVolume(), next->clickTrack->isMuted());
    if (song.ready())
    {
        latency.setPlayback(next->totalLatency);
        lastBlockPosEnd.store(-1.0, std::memory_order_relaxed);
    }
    publishSnapshot(std::move(next));
}

void AudioEngine::invalidatePlayback()
{
    if (playing.load() && lastTrackManager != nullptr) preparePlayback(*lastTrackManager);
    else                                               playbackDirty.store(true);
}

void AudioEngine::deferClipDestruction(std::vector<std::unique_ptr<AudioClip>>&& clips) { builder.keepUntilUnused(std::move(clips)); }

void AudioEngine::clearPlayback()
{
    auto cleared = std::make_shared<PlaybackSnapshot>();
    cleared->synths = snapshot.get()->synths;   // 鳴っている音の状態は、次に作る時へ引き継ぐ
    publishSnapshot(std::move(cleared));
    snapshot.waitUntilUnused();

    // トラックの INS を使うものも手放す。アプリの音は、次の AppTrackCaptures::sync が残ったトラックで戻す
    monitor.clear();
    appAudio.clear();
    liveMidi.stopAllNotes();
}

void AudioEngine::refreshGainEnvelopes()
{
    const auto snap = snapshot.get();
    for (auto& c : snap->clips)
        if (c.sourceClip != nullptr && c.envelope != nullptr) c.envelope->follow(c.sourceClip->getGainPoints());
}

// ── 停止中にも使うプラグイン ─────────────────────────────────────────

// 準備の済んでいないプラグインを呼ぶと落ちることがある。済んでいるものは触らない (残響などが消える)
void AudioEngine::ensureLiveChainPrepared(PluginChain& chain)
{
    chain.onLatencyChanged = [this] { invalidatePlayback(); };   // 先読みのオン / オフなどで遅れが変わったら、揃え直す
    if (chain.getActivePluginCountAtomic() > 0 && currentSampleRate > 0.0 && currentBufferSize > 0
        && ! chain.isPreparedFor(currentSampleRate, currentBufferSize))
        chain.prepareToPlay(currentSampleRate, currentBufferSize);
}

void AudioEngine::setMonitorChain(PluginChain* chain, int inputCh, bool stereo, float pan, float volumeDb)
{
    if (chain != nullptr) ensureLiveChainPrepared(*chain);
    monitor.setSource({ chain, inputCh, stereo, pan, juce::Decibels::decibelsToGain(volumeDb) });
}

void AudioEngine::ensureLiveMidiTargetPrepared(TrackManager& tm, int trackIdx)
{
    if (trackIdx < 0 || playing.load()) return;
    // 停止中は作り直さないので、並べ替えの後は、同じ番号が別のトラックを指していることがある
    const auto snap = snapshot.get();
    const auto* mp  = snap->midiOf(trackIdx);
    if (snap->synthOf(trackIdx) == nullptr || mp == nullptr || mp->track != tm.getTrack(trackIdx)) preparePlayback(tm);
}

void AudioEngine::setMirrorRing(std::shared_ptr<StreamMirrorRing> ring)
{
    if (ring != nullptr) ring->reset(currentSampleRate);   // 後で機器のレートが変わった時は audioDeviceAboutToStart が伝える
    mirrorRing.publish(std::move(ring));
}

// ── 機器 ─────────────────────────────────────────────────────────────

int AudioEngine::getNumInputChannels() const
{
    auto* device = deviceManager.getCurrentAudioDevice();
    return device != nullptr ? device->getActiveInputChannels().countNumberOfSetBits() : 0;
}

// 音の処理を分けるスレッドの数。音の本体と画面に 1 つずつ残す
int AudioEngine::workersToUse() const
{
    return forcedWorkerCount >= 0 ? forcedWorkerCount : juce::jmax(0, juce::SystemStats::getNumCpus() - 2);
}

// 機器が動き出す直前。まだコールバックは来ないので、音のスレッドが使うものをここで用意してよい
// (処理の途中で確保が起きないように、使う分を先に取っておく)
void AudioEngine::audioDeviceAboutToStart(juce::AudioIODevice* device)
{
    currentSampleRate = device->getCurrentSampleRate();
    currentBufferSize = device->getCurrentBufferSizeSamples();
    if (currentSampleRate > 0.0)
        latency.setDevice(currentSampleRate, device->getInputLatencyInSamples(), device->getOutputLatencyInSamples());

    const int n = currentBufferSize;
    workBuffer.setSize(2, n);
    previewBuf.setSize(juce::jmax(2, device->getActiveOutputChannels().countNumberOfSetBits()), n);
    reverbSend.buf.setSize(2, n, false, true, true);
    activeTracks.reserve((size_t) EngineMeters::kMaxTracks);
    EngineParts::prepareReverb(reverb, currentSampleRate);
    monitor.prepare(currentSampleRate, n);
    metronome.prepare(n);
    appAudio.prepare(n);
    meters.deviceChanged();
    if (const auto ring = mirrorRing.get()) ring->reset(currentSampleRate);   // レートが変わったので、溜め直させる
    workerPool.start(workersToUse());

    if (currentSampleRate > 0.0 && currentBufferSize > 0) prepareForNewDevice();
}

// プラグインと再生の準備を、新しいレートとブロックの長さでやり直す。古いまま動かすと、想定より長いブロックを
// 受け取って落ちるプラグインがある
void AudioEngine::prepareForNewDevice()
{
    masterChain->prepareToPlay(currentSampleRate, currentBufferSize);
    if (lastTrackManager != nullptr)
        for (auto* track : lastTrackManager->getTracks())
            track->getPluginChain().prepareToPlay(currentSampleRate, currentBufferSize);

    // 停止中なら、次に再生する時に作り直す。再生中は今すぐ。作り直しは画面のスレッドでしかできないので、
    // 別のスレッドから機器が動き直した時 (Mac の機器の構成の変更など) は、次の再生か編集まで待つ
    playbackDirty.store(true);
    const auto* mm = juce::MessageManager::getInstanceWithoutCreating();
    if (playing.load() && lastTrackManager != nullptr && mm != nullptr && mm->isThisTheMessageThread())
        preparePlayback(*lastTrackManager);
}

void AudioEngine::audioDeviceStopped()
{
    workerPool.stop();
    workBuffer.setSize(0, 0);
    previewBuf.setSize(0, 0);
}
