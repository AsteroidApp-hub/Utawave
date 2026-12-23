// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 機器から呼ばれる音声処理 (audio thread)。確保・ロック待ち・ファイルの読み書きはしない。
// 音の計算は書き出しと同じ EngineParts.h を使う。
#include "AudioEngine.h"
#include "EngineParts.h"
#include "../MIDI/InternalSynth.h"
#include "../RacePoint.h"

using namespace EngineParts;

namespace
{
    // 共有しているものを、短いロックの間に 1 回だけ受け取る
    template <typename Ptr>
    Ptr grab(juce::SpinLock& lock, const Ptr& shared)
    {
        const juce::SpinLock::ScopedLockType l(lock);
        return shared;
    }
}

// ── 入口 ─────────────────────────────────────────────────────────────

// いま動いているコールバックが抜けるまで待つ。機器が止まっていて抜けない時は false
bool AudioEngine::waitForCallbackToLeave() const
{
    const juce::uint32 entered = callbackEntered.load();
    for (int i = 0; i < 300; ++i)
    {
        if ((juce::int32) (callbackLeft.load() - entered) >= 0) return true;
        juce::Thread::sleep(1);
    }
    return false;
}

// ループの末尾がブロックの途中に来る時は、そこでブロックを 2 つに分けて処理する。分けないと
// 末尾を行き過ぎた分だけループの先頭が鳴らない (先頭ちょうどの MIDI ノートは丸ごと抜ける)。
void AudioEngine::audioDeviceIOCallbackWithContext(
    const float* const* inputChannelData, int numInputChannels,
    float* const* outputChannelData,      int numOutputChannels,
    int numSamples,
    const juce::AudioIODeviceCallbackContext&)
{
    callbackCount.fetch_add(1, std::memory_order_relaxed);
    callbackEntered.fetch_add(1);
    struct Leave { std::atomic<juce::uint32>& n; ~Leave() { n.fetch_add(1); } } leave { callbackLeft };

    constexpr int kMaxCh = 64;
    const bool canSplit = numInputChannels <= kMaxCh && numOutputChannels <= kMaxCh;
    int done = 0;
    while (done < numSamples)
    {
        int n = numSamples - done;
        if (canSplit && playing.load() && loopActive.load())
        {
            const double le = loopEndSecs.load(), pos = currentPosition.load();
            if ((le - loopStartSecs.load()) * currentSampleRate >= kMinLoopSplitSamples && pos < le)
                n = (int) juce::jlimit((juce::int64) 1, (juce::int64) n,
                                       (juce::int64) std::llround(juce::jmin((le - pos) * currentSampleRate, 1.0e9)));
        }
        if (n == numSamples)
        {
            processAudioSegment(inputChannelData, numInputChannels, outputChannelData, numOutputChannels, n);
            return;
        }
        const float* in[kMaxCh] = {};
        float* out[kMaxCh] = {};
        for (int ch = 0; inputChannelData != nullptr && ch < numInputChannels; ++ch)
            in[ch] = inputChannelData[ch] != nullptr ? inputChannelData[ch] + done : nullptr;
        for (int ch = 0; ch < numOutputChannels; ++ch)
            out[ch] = outputChannelData[ch] != nullptr ? outputChannelData[ch] + done : nullptr;
        processAudioSegment(inputChannelData != nullptr ? in : nullptr, numInputChannels, out, numOutputChannels, n);
        done += n;
    }
}

// 1 回分の処理。設定やトラックの一覧は先頭で 1 回だけ受け取り、最後まで同じものを使う。
// 受け取っている間は、画面側がトラックやプラグインを片付けるのを待ってくれる
void AudioEngine::processAudioSegment(const float* const* in, int numIn, float* const* out, int numOut, int n)
{
    juce::ScopedNoDenormals noDenormals;

    Segment s;
    s.in  = in;   s.numIn  = in != nullptr ? numIn : 0;
    s.out = out;  s.numOut = numOut;
    s.n   = n;
    s.snap     = grab(snapshotLock, activeSnapshot);
    s.rec      = grab(recConfigLock, activeRecConfig);
    s.settings = grab(appSettingsLock, activeAppSettings);
    s.monitor  = grab(monConfigLock, activeMonConfig);
    s.mirror   = grab(mirrorRingLock, activeMirrorRing);
    s.apps     = grab(appCaptureRingLock, activeAppCapVoices);
    UTAWAVE_RACE_POINT("audio.grabbed");
    s.monitoring = inputMonitoringActive.load();
    s.liveTarget = liveMidiTargetTrack.load();
    s.anySolo    = s.snap->anySoloed() || anyAppSoloed(s);

    if (n != vuCoefForSamples)
    {
        vuCoef = LevelMeter::coefFor(currentSampleRate, n);
        vuCoefForSamples = n;
    }
    std::fill(std::begin(trackMeterFed), std::end(trackMeterFed), false);
    for (int ch = 0; ch < numOut; ++ch) juce::FloatVectorOperations::clear(out[ch], n);

    updateInputMeters(s);
    applyPreviewNotes(*s.snap);
    receiveLiveMidi(s);

    if (playing.load()) processPlaying(s);
    else                processStopped(s);
}

// ソロの判定に、アプリ音声のトラックも含める (スナップショットの外にあるので別に見る)
bool AudioEngine::anyAppSoloed(const Segment& s)
{
    if (s.apps != nullptr)
        for (const auto& v : *s.apps)
            if (v != nullptr && v->solo.load(std::memory_order_relaxed)) return true;
    return false;
}

// ── 停止中 ───────────────────────────────────────────────────────────

// 停止中も、試聴の音・プラグインが自分で出す音・MIDI キーボード・モニターの返しは鳴らす
void AudioEngine::processStopped(Segment& s)
{
    // 残響を持ち越すと、次の再生で送りが出た瞬間に古い残響が漏れる
    if (reverbBusDirty) { masterReverbBus.reset(); reverbBusDirty = false; }

    previewSynths(s);

    // 書き出し中は、書き出しスレッドが同じプラグインを使っているので触らない
    if (! offlineRenderActive.load())
    {
        // ループの状態は停止中も伝える (Melodyne はこれでループ区間の表示とオン / オフを決める)
        fillPlayHead(playHead, currentPosition.load(), currentSampleRate, *s.settings,
                     /*playing*/ false, /*recording*/ false,
                     loopActive.load(), loopStartSecs.load(), loopEndSecs.load());
        previewTrackInserts(s);
        flushOldLiveTarget(s);
        previewLiveInserts(s, /*justStopped*/ ! midiFlushOnPlay);
    }
    midiFlushOnPlay = true;   // 次の再生開始で、音源に残った音を止める

    // マスターのメーターには試聴とアプリの音を出す。モニターの返しは含めない
    mixAppCapture(s, s.out, s.numOut);
    meterStoppedOutput(s);
    decayUnfedTrackMeters();

    mixInputMonitoring(s);
    pushMirror(s);
    declicker.reset();
}

// 停止中に鳴らす音を、再生中と同じ音量とパンで出力へ足す (マスターは通さない)
void AudioEngine::mixPreview(Segment& s, const Track* track, int trackIdx, const juce::AudioBuffer<float>& buf)
{
    const auto g = trackGains(track);
    for (int ch = 0; ch < s.numOut; ++ch)
        juce::FloatVectorOperations::addWithMultiply(
            s.out[ch], buf.getReadPointer(juce::jmin(ch, buf.getNumChannels() - 1)), ch == 0 ? g.l : g.r, s.n);
    meterTrack(trackIdx, buf, s.n, g);
}

void AudioEngine::previewSynths(Segment& s)
{
    // シンセはバッファの長さだけ進むので、必ず今回の長さに合わせる
    previewBuf.setSize(juce::jmax(2, s.numOut), s.n, false, false, true);
    for (int ti = 0; ti < (int) s.snap->synths.size(); ++ti)
    {
        auto* syn = s.snap->synthOf(ti);
        if (syn == nullptr) continue;

        previewBuf.clear();
        chainMidiScratch.clear();
        syn->processBlock(previewBuf, chainMidiScratch);

        const auto* mp = s.snap->midiOf(ti);
        const Track* track = mp != nullptr ? mp->track : nullptr;
        if (track == nullptr || ! track->isMuted()) mixPreview(s, track, ti, previewBuf);
    }
}

// 停止中にこの INS を処理してよいか。モニターの返しに使っているものは、同じブロックで 2 回通すと
// 中の状態 (ディレイなど) が壊れる。準備の済んでいないものも呼ばない
bool AudioEngine::canPreviewInserts(const Segment& s, PluginChain& chain) const
{
    return chain.getActivePluginCountAtomic() > 0 && ! s.isMonitorChain(chain)
        && chain.isPreparedFor(currentSampleRate, currentBufferSize);
}

// クリップは鳴らさないので入力は無音。プラグインが自分で出す音 (Melodyne のノート編集など) だけを拾う
void AudioEngine::previewTrackInserts(Segment& s)
{
    for (auto& [ti, track] : s.snap->clipTracks)
    {
        if (track == nullptr || ! s.snap->hasBuffer(ti)) continue;
        auto& chain = track->getPluginChain();
        auto* renderer = s.snap->rendererOf(ti);
        const bool useChain = canPreviewInserts(s, chain);
        if (renderer == nullptr && ! useChain) continue;

        // ARA の再生役は、止めた後に戻った再生位置をプラグインに伝えるためにも回す (ミュートでも)
        auto& buf = s.snap->silentBuffer(ti, s.n);
        if (renderer != nullptr) renderer->renderBlock(buf, s.n, &playHead);
        if (track->isMuted()) continue;
        if (useChain)
        {
            chainMidiScratch.clear();
            chain.processBlock(buf, chainMidiScratch, &playHead);
        }
        mixPreview(s, track, ti, buf);
    }
}

// 演奏先のトラックを切り替えた時、前のトラックの音源で押しっぱなしの音を止める。音は出さない
void AudioEngine::flushOldLiveTarget(Segment& s)
{
    const auto* mp = s.snap->midiOf(liveMidiChainFlush);
    liveMidiChainFlush = -1;
    if (mp == nullptr || mp->track == nullptr || ! s.snap->hasBuffer(mp->trackIdx)) return;
    auto& chain = mp->track->getPluginChain();
    if (! canPreviewInserts(s, chain)) return;

    chainMidiScratch.clear();
    addAllNotesOff(chainMidiScratch);
    chain.processBlock(s.snap->silentBuffer(mp->trackIdx, s.n), chainMidiScratch, &playHead);
}

// MIDI キーボードで弾いているトラックの INS (音源)。弾いていない間も、余韻のために回し続ける
void AudioEngine::previewLiveInserts(Segment& s, bool justStopped)
{
    const auto* mp = s.snap->midiOf(s.liveTarget);
    if (mp == nullptr || mp->track == nullptr || ! s.snap->hasBuffer(mp->trackIdx)) return;
    auto& chain = mp->track->getPluginChain();
    if (! canPreviewInserts(s, chain)) return;

    chainMidiScratch.clear();
    if (justStopped)   // 再生していたクリップの音が鳴り残らないように
        addClipNotesOff(chainMidiScratch, mp->events, mp->track->getTotalTransposeSemitones(), false);
    chainMidiScratch.addEvents(liveMidiScratch, 0, s.n, 0);

    // ミュート中も処理は続ける。止めると、その間に離した鍵が音源に伝わらず、解除後に鳴り続ける
    auto& buf = s.snap->silentBuffer(mp->trackIdx, s.n);
    chain.processBlock(buf, chainMidiScratch, &playHead);
    if (! mp->track->isMuted()) mixPreview(s, mp->track, mp->trackIdx, buf);
}

// ── 再生中 ───────────────────────────────────────────────────────────

void AudioEngine::processPlaying(Segment& s)
{
    workBuffer.setSize(juce::jmax(2, s.numOut), s.n, false, false, true);
    workBuffer.clear();
    s.pos = currentPosition.load();
    s.end = s.pos + (double) s.n / currentSampleRate;
    fillPlayHead(playHead, s.pos, currentSampleRate, *s.settings, /*playing*/ true, isRecordingActive.load(),
                 loopActive.load(), loopStartSecs.load(), loopEndSecs.load());

    UTAWAVE_RACE_POINT("audio.position");

    // トラック → フォルダ → リバーブ
    renderAudioTracks(s);
    renderMidiTracks(s);
    mixFolderBuses(s);
    decayUnfedTrackMeters();
    mixReverbBus(s);

    // つなぎ目の処理はマスターの前。マスターのプラグインに「プチッ」が入らないように
    if (const auto gen = playbackGen.load(std::memory_order_relaxed); gen != declickSeenGen)
    {
        declickSeenGen = gen;
        declicker.start(kDeclickLen);
    }
    declicker.process(workBuffer, s.n);

    if (masterChain)
    {
        chainMidiScratch.clear();
        runInserts(*masterChain, workBuffer, chainMidiScratch, &playHead);
    }
    workBuffer.applyGain(masterGain.load());

    // アプリの音はマスターを通さないが、メーターと配信ミラーには乗せる
    float* mix[2] = { workBuffer.getWritePointer(0), workBuffer.getWritePointer(1) };
    mixAppCapture(s, mix, 2);

    for (int ch = 0; ch < s.numOut; ++ch)
        juce::FloatVectorOperations::copy(s.out[ch], workBuffer.getReadPointer(ch), s.n);
    captureOutput(s);

    // ここから先は出力だけに足す
    mixMetronome(s);
    mixInputMonitoring(s);
    pushMirror(s);

    writeRecordings(s);
    masterMeter.measure(workBuffer, s.n, vuCoef);
    if (const float db = masterMeter.l.peakDb.load(); db > peakHoldL.load()) peakHoldL.store(db);
    if (const float db = masterMeter.r.peakDb.load(); db > peakHoldR.load()) peakHoldR.store(db);
    advancePosition(s);
}

// トラックごとの描画 (クリップ → INS → 遅延補正) は互いに独立なので、複数のコアに分ける。
// 足し合わせはトラック順に 1 本で行う = コア数が違っても同じ結果になる
void AudioEngine::renderAudioTracks(Segment& s)
{
    activeTrackIdxScratch.clear();
    activeTracksScratch.clear();
    for (auto& [ti, track] : s.snap->clipTracks)
        if (track != nullptr && s.snap->hasBuffer(ti) && isAudible(*track, s.snap->folderOf(ti), s.anySolo))
        {
            activeTrackIdxScratch.push_back(ti);
            activeTracksScratch.push_back(track);
        }

    struct Job { AudioEngine& self; Segment& s; } job { *this, s };
    const AudioWorkerPool::JobFn runJob = [](void* p, int ai)
    {
        auto& j = *static_cast<Job*>(p);
        j.self.renderAudioTrack(j.s, j.self.activeTrackIdxScratch[(size_t) ai], j.self.activeTracksScratch[(size_t) ai]);
    };

    const int count = (int) activeTrackIdxScratch.size();
    if (multicoreEnabled.load(std::memory_order_relaxed) && workerPool.getNumWorkers() > 0 && count >= kMinTracksForThreads)
        workerPool.parallelFor(count, runJob, &job);
    else
        for (int ai = 0; ai < count; ++ai) runJob(&job, ai);

    for (int ai = 0; ai < count; ++ai)
    {
        const int ti = activeTrackIdxScratch[(size_t) ai];
        addTrackOut(s, activeTracksScratch[(size_t) ai], ti, s.snap->trackBuffers[(size_t) ti]);
    }
}

// 並列に呼ばれる。触るのはこのトラックだけのもの (自分のバッファ・遅延ライン・チェーン・reader)
void AudioEngine::renderAudioTrack(Segment& s, int ti, Track* track)
{
    auto& snap = *s.snap;
    auto& buf  = snap.silentBuffer(ti, s.n);
    renderTrackClips(snap, ti, buf, snap.clipScratch[(size_t) ti], s.pos, s.n, /*allowStreaming*/ true);

    // 書き出し中は、書き出しスレッドが同じ再生役を使うので触らない
    if (auto* r = snap.rendererOf(ti); r != nullptr && ! offlineRenderActive.load())
        r->renderBlock(buf, s.n, &playHead);

    // モニターの返しに使っているチェーンは mixInputMonitoring が通すので、ここでは通さない
    if (auto& chain = track->getPluginChain(); ! s.isMonitorChain(chain))
    {
        juce::MidiBuffer none;   // 並列なので共有のものは使わない (空のままなら確保されない)
        runInserts(chain, buf, none, &playHead);
    }
    applyTrackDelay(snap.trackDelays, ti, buf, s.n);
}

// 1 トラック (またはフォルダ) の音を、フェーダーとパンを掛けて足す。フォルダの中なら、そのフォルダへ
void AudioEngine::addTrackOut(Segment& s, const Track* track, int ti, const juce::AudioBuffer<float>& buf)
{
    const auto g = trackGains(track);
    meterTrack(ti, buf, s.n, g);
    auto* folder = s.snap->busOf(ti);
    mixPostFader(track, buf, s.n, g, folder != nullptr ? folder->bus.begin(s.n) : workBuffer, reverbSend);
}

// 前のブロックの続きかどうかを調べる。続きでなければ、鳴っている音を止め、音色やベンドを送り直す
// (送らないと、再生開始位置より前で選んだ音色が音源に伝わらない)
AudioEngine::MidiRestart AudioEngine::checkMidiContinuity(Segment& s)
{
    const double prevEnd = lastBlockPosEnd.load(std::memory_order_relaxed);
    lastBlockPosEnd.store(s.end, std::memory_order_relaxed);

    MidiRestart r;
    r.stopNotes = midiFlushOnPlay;
    midiFlushOnPlay = false;
    r.resendState = prevEnd < 0.0 || r.stopNotes;
    if (! r.resendState && std::abs(s.pos - prevEnd) > 0.001)   // シーク / ループの折り返し
    {
        r.resendState = r.stopNotes = true;
        for (auto& syn : s.snap->synths) if (syn) syn->allNotesOff();
    }
    return r;
}

void AudioEngine::renderMidiTracks(Segment& s)
{
    const auto restart = checkMidiContinuity(s);
    for (auto& mp : s.snap->midi)
    {
        if (mp.track == nullptr || ! s.snap->hasBuffer(mp.trackIdx)) continue;
        if (mp.isSilent() && mp.trackIdx != s.liveTarget && mp.trackIdx != liveMidiChainFlush) continue;
        auto* syn = s.snap->synthOf(mp.trackIdx);
        if (syn == nullptr) continue;

        // 聞こえない間も処理は続ける。止めると、その間の note-off が音源に届かず、
        // ミュートやソロを解除した後に鳴りっぱなしになる
        const auto& buf = renderMidiTrack(s, mp, *syn, restart);
        if (isAudible(*mp.track, s.snap->folderOf(mp.trackIdx), s.anySolo))
            addTrackOut(s, mp.track, mp.trackIdx, buf);
    }
}

// 内蔵シンセが ON ならその音、OFF なら MIDI を INS (VST 音源) に渡して鳴らす
const juce::AudioBuffer<float>& AudioEngine::renderMidiTrack(Segment& s, MidiPlayback& mp, InternalSynth& syn, MidiRestart restart)
{
    auto& buf = s.snap->silentBuffer(mp.trackIdx, s.n);
    auto& mb  = synthMidiScratch;
    mb.clear();
    const int transpose = mp.track->getTotalTransposeSemitones();
    syn.setWaveform(mp.track->getSynthWaveform());

    // 並べる順番が大事: 前の音を止める → 音色やベンドを合わせる → 伸ばしている音を新しい高さで鳴らし直す
    const bool transposed = transpose != mp.lastTranspose;
    if (transposed)
    {
        syn.allNotesOff();
        addAllNotesOff(mb);
        mp.lastTranspose = transpose;
    }
    if (restart.stopNotes)   addClipNotesOff(mb, mp.events, transpose, mp.trackIdx != s.liveTarget);
    if (restart.resendState) addStateBefore(mb, mp.events, s.pos);
    if (transposed)          addHeldNotes(mb, mp.events, s.pos, transpose);
    addBlockEvents(mb, mp.events, s.pos, s.end, s.n, currentSampleRate, transpose);

    if (mp.track->isSynthEnabled()) syn.processBlock(buf, mb);

    // キーボードの音は、受け取った時にシンセへ直接渡してある。シンセの後で足さないと二重に鳴る
    if (mp.trackIdx == s.liveTarget) mb.addEvents(liveMidiScratch, 0, s.n, 0);
    if (mp.trackIdx == liveMidiChainFlush)
    {
        addAllNotesOff(mb);
        liveMidiChainFlush = -1;
    }
    runInserts(mp.track->getPluginChain(), buf, mb, &playHead);
    applyTrackDelay(s.snap->trackDelays, mp.trackIdx, buf, s.n);
    return buf;
}

// 中のトラックが 1 つも鳴っていないフォルダは処理しない (鳴っていないトラックと同じ扱い)
void AudioEngine::mixFolderBuses(Segment& s)
{
    for (auto& f : s.snap->folderBuses)
    {
        if (! f.bus.fed) continue;
        f.bus.fed = false;
        if (f.track == nullptr) continue;
        chainMidiScratch.clear();
        runInserts(f.track->getPluginChain(), f.bus.buf, chainMidiScratch, &playHead);
        addTrackOut(s, f.track, f.trackIdx, f.bus.buf);
    }
}

void AudioEngine::mixReverbBus(Segment& s)
{
    if (! reverbSend.fed) return;
    reverbSend.fed = false;
    masterReverbBus.processStereo(reverbSend.buf.getWritePointer(0), reverbSend.buf.getWritePointer(1), s.n);
    reverbBusDirty = true;
    addStereo(workBuffer, reverbSend.buf, s.n, {});
}

// 実時間での取り込み (マスターの後・クリックの前)
void AudioEngine::captureOutput(const Segment& s)
{
    if (! captureActive.load()) return;
    const int pos = captureWritePos.load();
    const int count = juce::jmin(s.n, captureTotalSamples.load() - pos);
    if (count <= 0) return;
    const juce::ScopedLock sl(captureLock);
    for (int ch = 0; ch < juce::jmin(2, captureBuffer.getNumChannels()); ++ch)
        captureBuffer.copyFrom(ch, pos, workBuffer, ch, 0, count);
    captureWritePos.store(pos + count);
}

// クリックは CLICK トラックがある時だけ鳴らす (カウントイン中も自動では鳴らさない)。
// プラグインの先読みがあるとトラックは遅れて鳴るので、クリックも同じだけ遅らせる。
// 遅らせている途中の音は、止めた後も最後まで出す
void AudioEngine::mixMetronome(Segment& s)
{
    const bool on = metronomeEnabled.load(), sounding = on || clickSynth.isRinging();
    if (sounding) clickDelayTail = s.snap->clickDelay.delaySamples;
    else          clickDelayTail = clickDelayTail > 0 ? clickDelayTail - s.n : -s.n;
    if (! sounding && clickDelayTail <= -s.n) return;

    if (clickResetPending.exchange(false, std::memory_order_relaxed)) clickSynth.reset();

    // 他のトラックがソロならクリックも黙る。CLICK 自身をソロにすれば、クリックだけが鳴る
    Track* click = s.snap->clickTrack;
    const bool allowed = ! s.anySolo || (click != nullptr && click->isSoloed());
    clickBuf.setSize(2, s.n, false, false, true);
    clickSynth.render(clickBuf.getWritePointer(0), s.n, currentSampleRate,
                      clickBlockAt(s.pos, s.settings.get()), /*allowNew*/ on && allowed);
    chainMidiScratch.clear();
    finishClick(click, clickBuf, chainMidiScratch, &playHead, s.snap->clickDelay, s.n);

    clickBuf.applyGain(metronomeVolume.load());
    const auto pan = s.numOut >= 2 ? balancePan(metronomePan.load()) : PanGains{};
    for (int ch = 0; ch < juce::jmin(2, s.numOut); ++ch)
        juce::FloatVectorOperations::addWithMultiply(s.out[ch], clickBuf.getReadPointer(ch), ch == 0 ? pan.l : pan.r, s.n);
}

// 再生位置を進める。ループの末尾まで来たら先頭へ戻す
void AudioEngine::advancePosition(Segment& s)
{
    const double sampleDur = 1.0 / currentSampleRate;
    double next = s.end;
    if (loopActive.load())
    {
        // 末尾を下から越えた時だけ戻す。末尾より後ろから再生を始めた時は、そのまま進む
        const double ls = loopStartSecs.load(), le = loopEndSecs.load();
        if (le > ls && s.pos < le && next >= le - 0.51 * sampleDur)
        {
            // 普通は末尾ちょうどで区切ってあるので先頭へ。分けられない極端に短いループだけ余りを足す
            next = next <= le + sampleDur ? ls : ls + std::fmod(next - ls, le - ls);
            onLoopWrapped(s, ls);
        }
    }
    UTAWAVE_RACE_POINT("audio.advance");
    // 処理している間に画面側がシークしていたら、そちらを優先する
    double expected = s.pos;
    currentPosition.compare_exchange_strong(expected, next);
}

void AudioEngine::onLoopWrapped(Segment& s, double loopStart)
{
    declicker.start(kLoopDeclickLen);
    clickSynth.reset();   // 先頭ちょうどの拍も鳴らす
    for (auto& t : s.rec->targets)
        if (t.liveBuffer != nullptr) t.liveBuffer->reset();   // 録音中の波形は周回ごとに描き直す

    // ループの途中から録音を始めた時も、2 周目からは先頭から録る。書き込みの開始位置を戻さないと、
    // 毎周「先頭〜録音を始めた位置」が欠けて、テイクの切り出しがずれていく
    if (isRecordingActive.load())
    {
        if (recordingStartSecs.load() > loopStart)     recordingStartSecs.store(loopStart);
        if (recordingWriteFromSecs.load() > loopStart) recordingWriteFromSecs.store(loopStart);
    }
    loopWrapCount.fetch_add(1);
}

// ── MIDI の受け取り ──────────────────────────────────────────────────

// 画面側 (ピアノロールなど) からの試聴。note < 0 は「全部止める」、trackIdx < 0 は全トラック
void AudioEngine::applyPreviewNotes(PlaybackSnapshot& snap)
{
    const juce::ScopedTryLock sl(previewMidiLock);
    if (! sl.isLocked()) return;
    for (const auto& p : pendingPreviewMidi)
    {
        if (p.note < 0 && p.trackIdx < 0)
        {
            for (auto& syn : snap.synths) if (syn) syn->allNotesOff();
        }
        else if (auto* syn = snap.synthOf(p.trackIdx))
        {
            if (p.note < 0)  syn->allNotesOff();
            else if (p.isOn) syn->noteOn(p.note, p.velocity);
            else             syn->noteOff(p.note);
        }
    }
    pendingPreviewMidi.clear();
}

// MIDI キーボード。内蔵シンセへはここで直接渡し、INS (音源) へは liveMidiScratch を後で渡す
void AudioEngine::receiveLiveMidi(Segment& s)
{
    liveMidiScratch.clear();
    {
        const juce::ScopedTryLock sl(liveMidiLock);
        if (sl.isLocked())
        {
            for (const auto& m : pendingLiveMidi) liveMidiScratch.addEvent(m, 0);
            pendingLiveMidi.clear();
        }
    }

    if (liveMidiLastTarget != s.liveTarget)   // 弾く先が変わった: 前のトラックで押している音を止める
    {
        if (auto* old = s.snap->synthOf(liveMidiLastTarget)) old->allNotesOff();
        liveMidiChainFlush = liveMidiLastTarget;
        liveMidiLastTarget = s.liveTarget;
    }

    auto* syn = s.snap->synthOf(s.liveTarget);
    if (syn == nullptr) return;

    // シンセが OFF のトラックでは鳴らし始めない (INS の音源と二重に鳴る)。止める方はいつでも渡す
    // (押したままシンセを OFF にした時に、鳴りっぱなしにしない)
    const auto* mp = s.snap->midiOf(s.liveTarget);
    const bool synthOn = mp != nullptr && mp->track != nullptr && mp->track->isSynthEnabled();
    for (const auto meta : liveMidiScratch)
    {
        const auto m = meta.getMessage();
        if      (m.isNoteOn())     { if (synthOn) syn->noteOn(m.getNoteNumber(), m.getFloatVelocity()); }
        else if (m.isNoteOff())    syn->noteOff(m.getNoteNumber());
        else if (m.isPitchWheel()) syn->setPitchWheel(m.getPitchWheelValue());
        else if (m.isAllNotesOff() || m.isAllSoundOff()) syn->allNotesOff();
    }
}

// ── 入力 (モニター / 録音 / アプリの音) ──────────────────────────────

// 入力モニターの返しを出力へ足す。INS・音量・パン・リバーブは返しにだけ掛け、録音には入れない。
// 書き出し中は休む (書き出しスレッドが同じ INS を使っている)
void AudioEngine::mixInputMonitoring(Segment& s)
{
    const bool  active = s.monitoring && ! offlineRenderActive.load() && s.numIn > 0 && s.numOut > 0;
    const float rs     = monitorReverbSend.load();

    // 残響を持ち越すと、次にモニターを入れた瞬間に漏れる
    if ((! active || rs <= 0.0001f) && monitorReverbDirty)
    {
        monitorReverbBus.reset();
        monitorReverbDirty = false;
    }
    if (! active) return;

    // トラックで選んだ入力を返す。モノは左右とも同じ音 (中央)、ステレオは次の ch を右へ
    const auto& m = *s.monitor;
    const int chL = juce::jlimit(0, s.numIn - 1, m.inputCh);
    const int chR = m.stereo ? juce::jlimit(0, s.numIn - 1, m.inputCh + 1) : chL;
    const float* src[2] = { s.in[chL], s.in[chR] };

    // 入力そのものは録音に使うので、写しを INS に通す
    if (m.chain != nullptr && m.chain->getActivePluginCountAtomic() > 0 && monitorChainBuf.getNumSamples() >= s.n)
    {
        monitorChainBuf.setSize(2, s.n, false, false, true);
        copyOrClear(monitorChainBuf, src, s.n, 1.0f);
        monitorMidiScratch.clear();
        m.chain->processBlock(monitorChainBuf, monitorMidiScratch, nullptr);
        for (int ch = 0; ch < 2; ++ch) src[ch] = monitorChainBuf.getReadPointer(ch);
    }

    const int  numOut = juce::jmin(2, s.numOut);
    const auto g = balancePan(m.pan, m.gain);
    for (int ch = 0; ch < numOut; ++ch)
        if (src[ch] != nullptr)
            juce::FloatVectorOperations::addWithMultiply(s.out[ch], src[ch], ch == 0 ? g.l : g.r, s.n);

    if (rs <= 0.0001f) return;
    monitorReverbBuf.setSize(2, s.n, false, false, true);
    copyOrClear(monitorReverbBuf, src, s.n, rs * m.gain);
    monitorReverbBus.processStereo(monitorReverbBuf.getWritePointer(0), monitorReverbBuf.getWritePointer(1), s.n);
    monitorReverbDirty = true;
    for (int ch = 0; ch < numOut; ++ch)
        juce::FloatVectorOperations::add(s.out[ch], monitorReverbBuf.getReadPointer(ch), s.n);
}

void AudioEngine::copyOrClear(juce::AudioBuffer<float>& dest, const float* const (&src)[2], int n, float gain)
{
    for (int ch = 0; ch < 2; ++ch)
    {
        if (src[ch] != nullptr) dest.copyFrom(ch, 0, src[ch], n, gain);
        else                    dest.clear(ch, 0, n);
    }
}

// アプリの音 (アプリケーショントラック) を out へ足す。録音と書き出しには入らない。
// 聞こえない間も読み進める (解除した時に、その時点の音から鳴るように)。長すぎるブロックは
// 作業領域の大きさごとに分ける (機器の設定が変わった直後に起きる)
void AudioEngine::mixAppCapture(Segment& s, float* const* out, int numOut)
{
    const int cap = (int) appCapScratchL.size();
    if (s.apps == nullptr || numOut <= 0 || out[0] == nullptr || cap <= 0) return;

    float* scratch[2] = { appCapScratchL.data(), appCapScratchR.data() };
    for (const auto& v : *s.apps)
    {
        if (v == nullptr || v->ring == nullptr) continue;
        const bool audible = ! v->mute.load(std::memory_order_relaxed)
                          && (! s.anySolo || v->solo.load(std::memory_order_relaxed));
        PanGains g { 0.0f, 0.0f };
        if (audible) g = { v->gainL.load(std::memory_order_relaxed), v->gainR.load(std::memory_order_relaxed) };

        for (int done = 0; done < s.n; )
        {
            const int m = juce::jmin(s.n - done, cap);
            v->reader.pull(*v->ring, scratch[0], scratch[1], m, currentSampleRate);
            juce::AudioBuffer<float> buf(scratch, 2, m);
            if (v->chain != nullptr)
            {
                appCapMidiScratch.clear();
                runInserts(*v->chain, buf, appCapMidiScratch, &playHead);
            }
            for (int ch = 0; ch < juce::jmin(2, numOut); ++ch)
                if (audible && out[ch] != nullptr)
                    juce::FloatVectorOperations::addWithMultiply(out[ch] + done, scratch[ch], ch == 0 ? g.l : g.r, m);
            done += m;
            if (done == s.n) meterTrack(v->trackIdx.load(std::memory_order_relaxed), buf, m, g);
        }
    }
}

// 録る入力を選ぶ。ステレオで録る時は必ず 2 ch 分を渡す。入力が 1 ch しか無ければ左を複製する
// (1 ch 分しか渡さないと、書き込み側が範囲外を読んで落ちる)
std::array<const float*, 2> AudioEngine::recordingInput(const Segment& s, int inputCh, bool stereo)
{
    int l = juce::jlimit(0, s.numIn - 1, inputCh);
    if (s.in[l] == nullptr) l = 0;
    int r = l;
    if (stereo && s.numIn >= 2)
    {
        r = juce::jlimit(0, s.numIn - 1, inputCh + 1);
        if (s.in[r] == nullptr) r = l;
    }
    return { s.in[l], s.in[r] };
}

// 録音 (FX を通さない生の入力)。最初に書いた位置を控えておき、クリップを置く時に
// 「ファイルの先頭はタイムラインのどこか」として使う
void AudioEngine::writeRecordings(Segment& s)
{
    UTAWAVE_RACE_POINT("audio.record");
    if (s.numIn <= 0 || ! playing.load()) return;

    // カウントイン / プリロールの間も録っておく (クリップの左端を伸ばせば出てくる)
    if (! s.rec->targets.empty() && s.pos >= recordingWriteFromSecs.load() - 1e-6)
    {
        if (recFirstWritePos.load(std::memory_order_relaxed) < 0.0)
        {
            wrapsAtFirstWrite.store(loopWrapCount.load());
            recFirstWritePos.store(s.pos);
        }
        for (auto& t : s.rec->targets)
        {
            if (t.writer == nullptr) continue;
            const auto in = recordingInput(s, t.inputCh, t.stereo);
            if (! t.writer->write(in.data(), s.n)) recDroppedBlocks.fetch_add(1);
            if (t.liveBuffer != nullptr) t.liveBuffer->pushSamples(in[0], s.n);

            // 音が来ているかだけを見る。来たと分かれば以降は測らない
            if (const float known = recPeak.load(std::memory_order_relaxed); known < 1.0e-3f)
                if (const float peak = LevelMeter::peakOf(in[0], s.n); peak > known)
                    recPeak.store(peak, std::memory_order_relaxed);
        }
        recordedSamples.fetch_add(s.n);
    }

    // 遡及録音: 再生している間ずっと裏で録る
    if (s.rec->retro != nullptr)
    {
        if (retroFirstWritePos.load(std::memory_order_relaxed) < 0.0) retroFirstWritePos.store(s.pos);
        const auto in = recordingInput(s, s.rec->retroInputCh, s.rec->retroStereo);
        if (! s.rec->retro->write(in.data(), s.n)) retroDroppedBlocks.fetch_add(1);
        if (s.rec->retroLiveBuf != nullptr) s.rec->retroLiveBuf->pushSamples(in[0], s.n);
    }
}

// ── メーター / ミラー ────────────────────────────────────────────────

void AudioEngine::updateInputMeters(const Segment& s)
{
    // 停止中は、録音かモニターのボタンが点いている時だけ測る。それ以外は静かに下げる
    if (s.numIn > 0 && (playing.load() || anyTrackRecArmed.load() || s.monitoring))
    {
        for (int ch = 0; ch < kMaxInputChannels; ++ch)
        {
            if (ch >= s.numIn)               inputMeters[ch].showSilence();
            else if (s.in[ch] != nullptr)    inputMeters[ch].measure(LevelMeter::peakOf(s.in[ch], s.n), vuCoef);
        }
        return;
    }
    for (auto& m : inputMeters) m.decay(vuCoef);
}

void AudioEngine::meterTrack(int trackIdx, const juce::AudioBuffer<float>& buf, int n, PanGains gains)
{
    if (trackIdx < 0 || trackIdx >= kMaxTracksMeters) return;
    trackMeters[trackIdx].measure(buf, n, vuCoef, gains);
    trackMeterFed[trackIdx] = true;
}

// このブロックで鳴らなかったトラック (ミュート・ソロ外・停止中) は下げる。下げないと最後の値で止まる
void AudioEngine::decayUnfedTrackMeters()
{
    const int count = juce::jmin(meterTrackCount.load(), kMaxTracksMeters);
    for (int t = 0; t < count; ++t)
        if (! trackMeterFed[t]) trackMeters[t].decay(vuCoef);
}

// 停止中のマスターのメーター。試聴やキーボードの音が出ていれば測り、無音なら下げる
void AudioEngine::meterStoppedOutput(const Segment& s)
{
    const float l = s.numOut >= 1 ? LevelMeter::peakOf(s.out[0], s.n) : 0.0f;
    const float r = s.numOut >= 2 ? LevelMeter::peakOf(s.out[1], s.n) : l;
    if (l > 1.0e-6f || r > 1.0e-6f)
    {
        masterMeter.l.measure(l, vuCoef);
        masterMeter.r.measure(r, vuCoef);
    }
    else
    {
        masterMeter.l.decay(vuCoef);
        masterMeter.r.decay(vuCoef);
    }
}

// 配信ミラー: 最後に出来上がった音 (モニターの返し込み) をもう 1 つの機器へ渡す
void AudioEngine::pushMirror(const Segment& s)
{
    if (s.mirror != nullptr && s.numOut > 0 && s.out[0] != nullptr)
        s.mirror->push(s.out[0], s.numOut > 1 ? s.out[1] : nullptr, s.n);
}
