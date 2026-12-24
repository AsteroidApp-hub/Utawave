// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 機器から呼ばれる音声処理 (audio thread)。確保・ロック待ち・ファイルの読み書きはしない。
// 音の計算は書き出しと同じ EngineParts.h を使う。
#include "AudioEngine.h"
#include "EngineParts.h"
#include "../MIDI/InternalSynth.h"
#include "../RacePoint.h"

using namespace EngineParts;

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

    constexpr int    kMaxCh = 64;
    constexpr double kMinLoopSplit = 256.0;   // これより短いループは分けない
    const bool canSplit = numInputChannels <= kMaxCh && numOutputChannels <= kMaxCh;
    int done = 0;
    while (done < numSamples)
    {
        int n = numSamples - done;
        if (canSplit && playing.load() && loop.active.load())
        {
            const double le = loop.end.load(), pos = currentPosition.load();
            if ((le - loop.start.load()) * currentSampleRate >= kMinLoopSplit && pos < le)
                n = (int) juce::jlimit((juce::int64) 1, (juce::int64) n,
                                       (juce::int64) std::llround(juce::jmin((le - pos) * currentSampleRate, 1.0e9)));
        }
        if (n == numSamples)
        {
            processSegment(inputChannelData, numInputChannels, outputChannelData, numOutputChannels, n);
            return;
        }
        const float* in[kMaxCh] = {};
        float* out[kMaxCh] = {};
        for (int ch = 0; inputChannelData != nullptr && ch < numInputChannels; ++ch)
            in[ch] = inputChannelData[ch] != nullptr ? inputChannelData[ch] + done : nullptr;
        for (int ch = 0; ch < numOutputChannels; ++ch)
            out[ch] = outputChannelData[ch] != nullptr ? outputChannelData[ch] + done : nullptr;
        processSegment(inputChannelData != nullptr ? in : nullptr, numInputChannels, out, numOutputChannels, n);
        done += n;
    }
}

// 1 回分の処理。設定やトラックの一覧は先頭で 1 回だけ受け取り、最後まで同じものを使う。
// 受け取っている間は、画面側がトラックやプラグインを片付けるのを待ってくれる
void AudioEngine::processSegment(const float* const* in, int numIn, float* const* out, int numOut, int n)
{
    juce::ScopedNoDenormals noDenormals;

    Segment s;
    s.in  = in;   s.numIn  = in != nullptr ? numIn : 0;
    s.out = out;  s.numOut = numOut;
    s.n   = n;
    s.snap     = snapshot.get();
    s.rec      = recording.getConfig();
    s.settings = songSettings.get();
    s.monitor  = monitor.getSource();
    s.mirror   = mirrorRing.get();
    s.apps     = appAudio.getVoices();
    UTAWAVE_RACE_POINT("audio.grabbed");
    s.monitoring = monitor.isActive();
    s.liveTarget = liveMidi.getTarget();
    s.anySolo    = s.snap->anySoloed() || AppAudioMix::anySoloed(s.apps.get());

    for (int ch = 0; ch < numOut; ++ch) juce::FloatVectorOperations::clear(out[ch], n);
    meters.beginBlock(currentSampleRate, n);
    // 停止中の入力は、録音かモニターのボタンが点いている時だけ測る
    meters.measureInputs(s.in, s.numIn, n, playing.load() || anyTrackRecArmed.load() || s.monitoring);
    liveMidi.receive(*s.snap, s.liveTarget);

    if (playing.load()) processPlaying(s);
    else                processStopped(s);
}

// ── 停止中 ───────────────────────────────────────────────────────────

// 停止中も、試聴の音・プラグインが自分で出す音・MIDI キーボード・モニターの返しは鳴らす
void AudioEngine::processStopped(Segment& s)
{
    // 残響を持ち越すと、次の再生で送りが出た瞬間に古い残響が漏れる
    if (std::exchange(reverbDirty, false)) reverb.reset();

    previewSynths(s);

    // 書き出し中は、書き出しスレッドが同じプラグインを使っているので触らない
    if (! offlineRenderActive.load())
    {
        // ループの状態は停止中も伝える (Melodyne はこれでループ区間の表示とオン / オフを決める)
        playHead.update(currentPosition.load(), currentSampleRate, *s.settings, /*playing*/ false, /*recording*/ false, &loop);
        previewTrackInserts(s);
        flushOldLiveTarget(s);
        previewLiveInserts(s, /*justStopped*/ ! midiFlushOnPlay);
    }
    midiFlushOnPlay = true;   // 次の再生開始で、音源に残った音を止める

    // マスターのメーターには試聴とアプリの音を出す。モニターの返しは含めない
    appAudio.mix(s.apps.get(), s.anySolo, s.out, s.numOut, s.n, currentSampleRate, &playHead, meters);
    meters.measureStopped(s.out, s.numOut, s.n);
    meters.decayUnfedTracks();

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
    meters.measureTrack(trackIdx, buf, s.n, g);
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
        noMidi.clear();
        syn->processBlock(previewBuf, noMidi);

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
            noMidi.clear();
            chain.processBlock(buf, noMidi, &playHead);
        }
        mixPreview(s, track, ti, buf);
    }
}

// 演奏先のトラックを切り替えた時、前のトラックの音源で押しっぱなしの音を止める。音は出さない
void AudioEngine::flushOldLiveTarget(Segment& s)
{
    const auto* mp = s.snap->midiOf(liveMidi.getTrackToSilence());
    liveMidi.silenced();
    if (mp == nullptr || mp->track == nullptr || ! s.snap->hasBuffer(mp->trackIdx)) return;
    auto& chain = mp->track->getPluginChain();
    if (! canPreviewInserts(s, chain)) return;

    noMidi.clear();
    addAllNotesOff(noMidi);
    chain.processBlock(s.snap->silentBuffer(mp->trackIdx, s.n), noMidi, &playHead);
}

// MIDI キーボードで弾いているトラックの INS (音源)。弾いていない間も、余韻のために回し続ける
void AudioEngine::previewLiveInserts(Segment& s, bool justStopped)
{
    const auto* mp = s.snap->midiOf(s.liveTarget);
    if (mp == nullptr || mp->track == nullptr || ! s.snap->hasBuffer(mp->trackIdx)) return;
    auto& chain = mp->track->getPluginChain();
    if (! canPreviewInserts(s, chain)) return;

    noMidi.clear();
    if (justStopped)   // 再生していたクリップの音が鳴り残らないように
        addClipNotesOff(noMidi, mp->events, mp->track->getTotalTransposeSemitones(), false);
    noMidi.addEvents(liveMidi.getEvents(), 0, s.n, 0);

    // ミュート中も処理は続ける。止めると、その間に離した鍵が音源に伝わらず、解除後に鳴り続ける
    auto& buf = s.snap->silentBuffer(mp->trackIdx, s.n);
    chain.processBlock(buf, noMidi, &playHead);
    if (! mp->track->isMuted()) mixPreview(s, mp->track, mp->trackIdx, buf);
}

// ── 再生中 ───────────────────────────────────────────────────────────

void AudioEngine::processPlaying(Segment& s)
{
    workBuffer.setSize(juce::jmax(2, s.numOut), s.n, false, false, true);
    workBuffer.clear();
    s.pos = currentPosition.load();
    s.end = s.pos + (double) s.n / currentSampleRate;
    playHead.update(s.pos, currentSampleRate, *s.settings, /*playing*/ true, recording.isActive(), &loop);

    UTAWAVE_RACE_POINT("audio.position");

    // トラック → フォルダ → リバーブ
    renderAudioTracks(s);
    renderMidiTracks(s);
    mixFolderBuses(s);
    meters.decayUnfedTracks();
    mixReverbBus(s);

    // つなぎ目の処理はマスターの前。マスターのプラグインに「プチッ」が入らないように
    if (const auto gen = playbackGen.load(std::memory_order_relaxed); gen != seenGen)
    {
        seenGen = gen;
        declicker.start(256);   // 約 5 ms
    }
    declicker.process(workBuffer, s.n);

    noMidi.clear();
    runInserts(*masterChain, workBuffer, noMidi, &playHead);
    workBuffer.applyGain(masterGain.load());

    // アプリの音はマスターを通さないが、メーターと配信ミラーには乗せる
    float* mix[2] = { workBuffer.getWritePointer(0), workBuffer.getWritePointer(1) };
    appAudio.mix(s.apps.get(), s.anySolo, mix, 2, s.n, currentSampleRate, &playHead, meters);

    for (int ch = 0; ch < s.numOut; ++ch)
        juce::FloatVectorOperations::copy(s.out[ch], workBuffer.getReadPointer(ch), s.n);

    // ここから先は出力だけに足す
    // クリックは、ほかのトラックがソロなら黙る。CLICK 自身をソロにすれば、クリックだけが鳴る
    auto* click = s.snap->clickTrack;
    metronome.mix(s.out, s.numOut, s.n, currentSampleRate, s.pos, s.settings.get(), click,
                  ! s.anySolo || (click != nullptr && click->isSoloed()), s.snap->clickDelay, &playHead);
    mixInputMonitoring(s);
    pushMirror(s);

    UTAWAVE_RACE_POINT("audio.record");
    if (playing.load()) recording.write(*s.rec, s.in, s.numIn, s.n, s.pos, loop.wraps.load());
    meters.measureMaster(workBuffer, s.n);
    advancePosition(s);
}

// トラックごとの描画 (クリップ → INS → 遅延補正) は互いに独立なので、複数のコアに分ける。
// 足し合わせはトラック順に 1 本で行う = コア数が違っても同じ結果になる
void AudioEngine::renderAudioTracks(Segment& s)
{
    activeTracks.clear();
    for (const auto& [ti, track] : s.snap->clipTracks)
        if (track != nullptr && s.snap->hasBuffer(ti) && isAudible(*track, s.snap->folderOf(ti), s.anySolo))
            activeTracks.emplace_back(ti, track);

    struct Job { AudioEngine& self; Segment& s; } job { *this, s };
    const AudioWorkerPool::JobFn runJob = [](void* p, int i)
    {
        auto& j = *static_cast<Job*>(p);
        const auto& [ti, track] = j.self.activeTracks[(size_t) i];
        j.self.renderAudioTrack(j.s, ti, track);
    };

    const int count = (int) activeTracks.size();
    if (multicoreEnabled.load(std::memory_order_relaxed) && workerPool.getNumWorkers() > 0 && count >= kMinTracksForThreads)
        workerPool.parallelFor(count, runJob, &job);
    else
        for (int i = 0; i < count; ++i) runJob(&job, i);

    for (const auto& [ti, track] : activeTracks) addTrackOut(s, track, ti, s.snap->trackBuffers[(size_t) ti]);
}

// 並列に呼ばれる。触るのはこのトラックだけのもの (自分のバッファ・遅延ライン・チェーン・reader)
void AudioEngine::renderAudioTrack(Segment& s, int ti, Track* track)
{
    auto& snap = *s.snap;
    auto& buf  = snap.silentBuffer(ti, s.n);
    snap.addClips(ti, buf, snap.clipScratch[(size_t) ti], s.pos, s.n,
                  { currentSampleRate, recording.getMuteFrom(), diskStreamingEnabled.load(std::memory_order_relaxed) });

    // 書き出し中は、書き出しスレッドが同じ再生役を使うので触らない
    if (auto* r = snap.rendererOf(ti); r != nullptr && ! offlineRenderActive.load())
        r->renderBlock(buf, s.n, &playHead);

    // モニターの返しに使っているチェーンは mixInputMonitoring が通すので、ここでは通さない
    if (auto& chain = track->getPluginChain(); ! s.isMonitorChain(chain))
    {
        juce::MidiBuffer none;   // 並列なので共有のものは使わない (空のままなら確保されない)
        runInserts(chain, buf, none, &playHead);
    }
    snap.delayTrack(ti, buf, s.n);
}

// 1 トラック (またはフォルダ) の音を、フェーダーとパンを掛けて足す。フォルダの中なら、そのフォルダへ
void AudioEngine::addTrackOut(Segment& s, const Track* track, int ti, const juce::AudioBuffer<float>& buf)
{
    const auto g = trackGains(track);
    meters.measureTrack(ti, buf, s.n, g);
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
        s.snap->stopAllNotes();
    }
    return r;
}

void AudioEngine::renderMidiTracks(Segment& s)
{
    const auto restart = checkMidiContinuity(s);
    for (auto& mp : s.snap->midi)
    {
        if (mp.track == nullptr || ! s.snap->hasBuffer(mp.trackIdx)) continue;
        if (mp.isSilent() && mp.trackIdx != s.liveTarget && mp.trackIdx != liveMidi.getTrackToSilence()) continue;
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
const juce::AudioBuffer<float>& AudioEngine::renderMidiTrack(Segment& s, PlaybackSnapshot::Midi& mp, InternalSynth& syn, MidiRestart restart)
{
    auto& buf = s.snap->silentBuffer(mp.trackIdx, s.n);
    auto& mb  = synthMidi;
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
    if (mp.trackIdx == s.liveTarget) mb.addEvents(liveMidi.getEvents(), 0, s.n, 0);
    if (mp.trackIdx == liveMidi.getTrackToSilence())
    {
        addAllNotesOff(mb);
        liveMidi.silenced();
    }
    runInserts(mp.track->getPluginChain(), buf, mb, &playHead);
    s.snap->delayTrack(mp.trackIdx, buf, s.n);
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
        noMidi.clear();
        runInserts(f.track->getPluginChain(), f.bus.buf, noMidi, &playHead);
        addTrackOut(s, f.track, f.trackIdx, f.bus.buf);
    }
}

void AudioEngine::mixReverbBus(Segment& s)
{
    if (! reverbSend.fed) return;
    reverbSend.fed = false;
    reverb.processStereo(reverbSend.buf.getWritePointer(0), reverbSend.buf.getWritePointer(1), s.n);
    reverbDirty = true;
    addStereo(workBuffer, reverbSend.buf, s.n, {});
}

// 再生位置を進める。ループの末尾まで来たら先頭へ戻す
void AudioEngine::advancePosition(Segment& s)
{
    const double sampleDur = 1.0 / currentSampleRate;
    double next = s.end;
    if (loop.active.load())
    {
        // 末尾を下から越えた時だけ戻す。末尾より後ろから再生を始めた時は、そのまま進む
        const double ls = loop.start.load(), le = loop.end.load();
        if (le > ls && s.pos < le && next >= le - 0.51 * sampleDur)
        {
            // 普通は末尾ちょうどで区切ってあるので先頭へ。分けられない極端に短いループだけ余りを足す
            next = next <= le + sampleDur ? ls : ls + std::fmod(next - ls, le - ls);
            declicker.start(64);   // 約 1.3 ms (長いと、先頭の音の立ち上がりが鈍る)
            metronome.loopWrapped();
            recording.loopWrapped(*s.rec, ls);
            loop.wraps.fetch_add(1);
        }
    }
    UTAWAVE_RACE_POINT("audio.advance");
    // 処理している間に画面側がシークしていたら、そちらを優先する
    double expected = s.pos;
    currentPosition.compare_exchange_strong(expected, next);
}

// ── どちらでも ───────────────────────────────────────────────────────

// 書き出し中は休む (書き出しのスレッドが同じ INS を使っている)
void AudioEngine::mixInputMonitoring(Segment& s)
{
    monitor.mix(*s.monitor, s.monitoring && ! offlineRenderActive.load(), s.in, s.numIn, s.out, s.numOut, s.n);
}

// 配信ミラー: 最後に出来上がった音 (モニターの返し込み) をもう 1 つの機器へ渡す
void AudioEngine::pushMirror(const Segment& s)
{
    if (s.mirror != nullptr && s.numOut > 0 && s.out[0] != nullptr)
        s.mirror->push(s.out[0], s.numOut > 1 ? s.out[1] : nullptr, s.n);
}
