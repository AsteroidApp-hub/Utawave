// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 書き出し (オフライン描画)。再生と同じ音になるよう、音の計算は EngineParts.h を共通で使う。
#include "AudioEngine.h"
#include "EngineParts.h"
#include "../MIDI/InternalSynth.h"
#include <unordered_map>
#include <unordered_set>

using namespace EngineParts;

// 書き出し 1 回分。作った時に対象トラックと遅延を決め (途中で変えない)、run() で最後まで描く
struct AudioEngine::OfflineRender
{
    OfflineRender(AudioEngine& e, double startSec, int totalSamples,
                  const std::vector<int>& includeTracks, bool preFader, bool includeClick);

    void run(juce::AudioBuffer<float>& out, const std::function<void(double)>& progress,
             const std::function<bool()>& shouldCancel);

private:
    // プラグインを「書き出し用」に切り替えておく。片付ける時に必ず再生用へ戻す
    struct BounceSession
    {
        BounceSession(AudioEngine& e, double sampleRate, int blockSize);
        ~BounceSession();

        // 準備し直して、遅延 (サンプル) を返す
        int prepare(PluginChain& chain);
        int prepare(const std::shared_ptr<ExternalClipRenderer>& renderer);

        AudioEngine& eng;
        const double sr;
        const int    block;
        PluginChain* untouchable { nullptr };
        std::vector<PluginChain*> chains;
        std::vector<std::shared_ptr<ExternalClipRenderer>> renderers;
    };

    // どのトラックを混ぜるか。明示の一覧があればそれだけ、無ければミュート / ソロに従う
    struct Targets
    {
        bool explicitList { false };
        std::unordered_set<int> include;
        bool anySolo { false };

        bool has(int trackIdx, const Track* t, const Track* folder) const
        {
            if (t == nullptr) return false;
            return explicitList ? include.count(trackIdx) > 0 : isAudible(*t, folder, anySolo);
        }
    };

    struct FolderMix { Track* track { nullptr }; MixBus bus; };

    void measureDelays(bool includeClick);
    int  folderLatency(Track* folder);
    static void setDelay(TrackDelay& d, int samples, int blockSize);

    void renderBlock(double posStart, int n);
    void collectActiveTracks(const PlaybackSnapshot& snap);
    void renderAudioTracks(PlaybackSnapshot& snap, double posStart, int n);
    void renderAudioTrack(PlaybackSnapshot& snap, int ai, double posStart, int n);
    void renderMidiTrack(MidiPlayback& mp, double posStart, int n);
    void addTrackOut(const PlaybackSnapshot& snap, int trackIdx, Track* track, const juce::AudioBuffer<float>& buf, int n);
    void mixFolders(int n);
    void mixReverb(int n);
    void renderClick(Track* click, double posStart, int n);
    void copyToOutput(juce::AudioBuffer<float>& out, int feedPos, int n) const;

    AudioEngine& eng;
    const double sr, startSec;
    const int    totalSamples, blockSize;
    const bool   preFader;

    // 始めた時のスナップショット。フォルダやチェーンの Track* を最後まで生かしておく
    const std::shared_ptr<PlaybackSnapshot> startSnap;
    std::shared_ptr<const AppSettings> cfg;
    EnginePlayHead head;      // 再生用の playHead は audio thread 専用なので、自分のものを持つ
    BounceSession  bounce;
    Targets        targets;

    // プラグイン遅延補正 (PDC)
    int  masterLatency { 0 }, totalSkip { 0 };
    std::vector<TrackDelay> trackDelays;     // 添字 = トラック番号
    TrackDelay clickDelay;
    bool clickPlays { false };
    std::unordered_map<Track*, int> folderLatencies;

    // 1 ブロック分の作業領域 (ループの外で確保して使い回す)
    juce::AudioBuffer<float> mix, midiBuf, clickBuf;
    MixBus                   send;
    std::vector<FolderMix>   folders;
    std::vector<int>         activeIdx;
    std::vector<Track*>      activeTracks;
    std::vector<juce::AudioBuffer<float>> trackBufs, scratchBufs;   // 鳴るトラックの順
    juce::MidiBuffer         midi, noMidi;
    PanGains                 clickGains;

    // ブロックをまたいで続く音。再生用のものは audio thread と共有なので、書き出し専用に持つ
    juce::Reverb reverb;
    ClickSynth   clickSynth;
    std::unordered_map<int, std::unique_ptr<InternalSynth>> synths;
    bool         firstBlock { true };
    double       blockEnd { 0.0 };     // = 次のブロックの先頭

    AudioWorkerPool pool;
};

void AudioEngine::renderOfflineRange(double startSec, double endSec,
                                      juce::AudioBuffer<float>& outBuffer,
                                      std::function<void(double)> progress,
                                      const std::vector<int>& includeTracks,
                                      bool preFader, bool includeClick,
                                      std::function<bool()> shouldCancel)
{
    // 書き出しは別スレッドで走るので、デバイスコールバック側の設定は効かない (スレッドごと)
    juce::ScopedNoDenormals noDenormals;

    if (endSec <= startSec || currentSampleRate <= 0.0) return;

    const int totalSamples = (int) std::round((endSec - startSec) * currentSampleRate);
    if (totalSamples <= 0)
    {
        // 半サンプル未満の範囲。0 チャンネルのまま返すと書き込み側が受け付けないので、空の 2ch にする
        outBuffer.setSize(2, 0, false, true, true);
        return;
    }

    if (outBuffer.getNumSamples() < totalSamples || outBuffer.getNumChannels() < 2)
        outBuffer.setSize(2, totalSamples, false, true, true);
    outBuffer.clear();

    OfflineRender(*this, startSec, totalSamples, includeTracks, preFader, includeClick)
        .run(outBuffer, progress, shouldCancel);
}

// ── 準備 ─────────────────────────────────────────────────────────────

// プラグインの準備と片付けは画面のスレッドで行う (VST3 の決まり)。書き出しのスレッドで行うと、自分の画面を
// 動かしている最中のプラグインとぶつかって落ちたり、ロックを持ったまま画面を待って止まったりする。
// 頼んだ側は、終わるまで画面を動かし続けること (ProgressJob)
template <typename Fn>
static void onMessageThread(Fn&& fn)
{
    if (juce::MessageManager::getInstanceWithoutCreating() == nullptr
        || juce::MessageManager::existsAndIsCurrentThread()
        || ! juce::MessageManager::callSync(fn))
        fn();
}

// ブロックの大きさは再生と同じにする。プラグインは準備した時と違う大きさで呼ばれると、中で溜め直して
// 「報告に無い遅れ」が乗ることがある。下限では丸めない (小さいバッファの機器でずれる)
AudioEngine::OfflineRender::OfflineRender(AudioEngine& e, double start, int total,
                                          const std::vector<int>& includeTracks, bool pre, bool includeClick)
    : eng(e), sr(e.currentSampleRate), startSec(start), totalSamples(total),
      blockSize(e.currentBufferSize > 0 ? juce::jmin(e.currentBufferSize, 8192) : 1024),
      preFader(pre),
      startSnap(e.grabSnapshot()), cfg(e.grabAppSettings()),
      bounce(e, sr, blockSize),
      mix(2, blockSize), midiBuf(2, blockSize), clickBuf(2, blockSize)
{
    // 対象はここで決めて最後まで変えない。途中でミュート / ソロが変わった時に、遅延の補正と
    // 混ぜるトラックが食い違わないようにするため
    targets.explicitList = ! includeTracks.empty();
    targets.include.insert(includeTracks.begin(), includeTracks.end());
    targets.anySolo = ! targets.explicitList && startSnap->anySoloed();

    for (auto& fb : startSnap->folderBuses)
        if (fb.track != nullptr)
            folders.push_back({ fb.track, { juce::AudioBuffer<float>(2, blockSize), false } });

    onMessageThread([&] { measureDelays(includeClick); });
    prepareReverb(reverb, sr);

    // 再生用のワーカーは audio thread 専用なので、書き出しの間だけ自分のものを起こす。
    // 「オーディオのマルチコア処理」が OFF なら 1 本で処理する (スレッド非対応のプラグイン向け)
    if (eng.multicoreEnabled.load())
        pool.start(eng.forcedWorkerCount >= 0 ? eng.forcedWorkerCount
                                              : juce::jmax(0, juce::SystemStats::getNumCpus() - 2));
}

// 書き出し中は、停止中のプレビューとモニターの返しを休ませる。同じプラグインを 2 つのスレッドから
// 交互に呼ぶと、書き出した音が壊れる。フラグを立てる前から動いていたコールバックが抜けるのを待ってから
// 準備し直す。機器が固まっていて抜けない時だけ、モニター中のチェーンには触らない
AudioEngine::OfflineRender::BounceSession::BounceSession(AudioEngine& e, double sampleRate, int blockSize)
    : eng(e), sr(sampleRate), block(blockSize)
{
    eng.offlineRenderActive.store(true);
    if (! eng.waitForCallbackToLeave())
    {
        const juce::SpinLock::ScopedLockType l(eng.monConfigLock);
        if (eng.activeMonConfig) untouchable = eng.activeMonConfig->chain;
    }
}

// 戻す設定は今の値を使う。書き出し中に機器が切り替わっていると、始めた時の値では古い。
// プレビューとモニターを再開する (フラグを下ろす) のは、全部戻し終えてから
AudioEngine::OfflineRender::BounceSession::~BounceSession()
{
    onMessageThread([this]
    {
        const double s = eng.currentSampleRate > 0.0 ? eng.currentSampleRate : sr;
        const int    b = eng.currentBufferSize > 0   ? eng.currentBufferSize : block;
        for (auto* c : chains)    c->setOfflineRenderMode(false, s, b);
        for (auto& r : renderers) r->setOfflineRenderMode(false, s, b);
    });
    eng.offlineRenderActive.store(false);
}

// オーバーサンプリングや先読みのあるプラグインは、再生用に確保したまま書き出しで呼ぶと落ちることがある。
// 準備し直すのは、直前まで鳴っていた残響などが曲の頭に混ざらないようにする意味もある
int AudioEngine::OfflineRender::BounceSession::prepare(PluginChain& chain)
{
    if (chain.getNumPlugins() == 0) return 0;
    if (&chain == untouchable)
    {
        if (! chain.isPreparedFor(sr, block)) chain.prepareToPlay(sr, block);
    }
    else
    {
        chain.setOfflineRenderMode(true, sr, block);
        chains.push_back(&chain);
    }
    return chain.getTotalLatencySamples();
}

int AudioEngine::OfflineRender::BounceSession::prepare(const std::shared_ptr<ExternalClipRenderer>& r)
{
    if (r == nullptr) return 0;
    r->setOfflineRenderMode(true, sr, block);
    renderers.push_back(r);
    return r->getLatencySamples();
}

int AudioEngine::OfflineRender::folderLatency(Track* folder)
{
    if (folder == nullptr) return 0;
    if (const auto it = folderLatencies.find(folder); it != folderLatencies.end()) return it->second;
    return folderLatencies[folder] = bounce.prepare(folder->getPluginChain());
}

void AudioEngine::OfflineRender::setDelay(TrackDelay& d, int samples, int blockSize)
{
    d.delaySamples = samples;
    if (samples > 0) d.buf.setSize(2, samples + blockSize, false, true, true);
}

// プラグインの遅延を揃える。一番遅いトラックに他を合わせ、全体の遅れ (トラックの最大 + マスター) は
// 先頭に余分に描いて読み飛ばす。遅延のあるプラグインが無ければ何もしないのと同じ。
//  - Pre-Fader は波形だけ (INS を通さない) なので、INS の遅延は 0
//  - ARA の修正はクリップの中身なので、Pre-Fader でも通す (キー変更 / 伸縮と同じ扱い)
//  - フォルダの中のトラックは、自分の INS + フォルダの INS
//  - クリックはマスターを通らず最後に足すので、残りの分だけ遅らせる
void AudioEngine::OfflineRender::measureDelays(bool includeClick)
{
    const auto& s = *startSnap;
    std::vector<std::pair<int, int>> latencies;   // トラック番号, 遅延
    int maxLatency = 0, maxIdx = -1;

    auto measure = [&](int ti, Track* t)
    {
        Track* folder = s.folderOf(ti);
        if (! targets.has(ti, t, folder)) return;
        int lat = ti >= 0 && ti < (int) s.clipRenderers.size() ? bounce.prepare(s.clipRenderers[(size_t) ti]) : 0;
        if (! preFader) lat += bounce.prepare(t->getPluginChain()) + folderLatency(folder);
        latencies.emplace_back(ti, lat);
        maxLatency = juce::jmax(maxLatency, lat);
        maxIdx     = juce::jmax(maxIdx, ti);
    };
    for (auto& [ti, t] : s.clipTracks) measure(ti, t);
    for (auto& mp : s.midi)            measure(mp.trackIdx, mp.track);

    int clickLatency = 0;
    if (auto* click = s.clickTrack)
    {
        // stems では混ぜない。2 ミックスは一覧を渡してくるので、鳴らすかを includeClick で受け取る
        clickPlays = includeClick || (! targets.explicitList && isAudible(*click, nullptr, targets.anySolo));
        if (clickPlays) clickLatency = bounce.prepare(click->getPluginChain());
    }
    maxLatency = juce::jmax(maxLatency, clickLatency);

    if (! preFader && eng.masterChain) masterLatency = bounce.prepare(*eng.masterChain);
    totalSkip = maxLatency + masterLatency;

    if (maxLatency > 0 && maxIdx >= 0)
    {
        trackDelays.resize((size_t) (maxIdx + 1));
        for (auto& [ti, lat] : latencies) setDelay(trackDelays[(size_t) ti], maxLatency - lat, blockSize);
    }
    setDelay(clickDelay, totalSkip - clickLatency, blockSize);
}

// ── 描画 ─────────────────────────────────────────────────────────────

void AudioEngine::OfflineRender::run(juce::AudioBuffer<float>& out, const std::function<void(double)>& progress,
                                     const std::function<bool()>& shouldCancel)
{
    const int toRender = totalSamples + totalSkip;
    for (int pos = 0; pos < toRender; )
    {
        if (shouldCancel && shouldCancel()) return;   // 呼び出し側が結果を捨てる
        const int n = juce::jmin(blockSize, toRender - pos);
        blockEnd = startSec + (double) (pos + n) / sr;
        renderBlock(startSec + (double) pos / sr, n);
        copyToOutput(out, pos, n);
        pos += n;
        if (progress) progress((double) pos / (double) toRender);
    }
}

void AudioEngine::OfflineRender::renderBlock(double posStart, int n)
{
    mix.setSize(2, n, false, false, true);
    mix.clear();
    if (cfg) fillPlayHead(head, posStart, sr, *cfg, /*playing*/ true, /*recording*/ false, /*looping*/ false, 0.0, 0.0);

    bool clickOn = false;
    {
        const auto snap = eng.grabSnapshot();
        collectActiveTracks(*snap);
        renderAudioTracks(*snap, posStart, n);

        // 合算はトラック順に 1 本で行う (足す順が決まっているので、コア数が違っても同じ結果になる)
        for (size_t ai = 0; ai < activeIdx.size(); ++ai)
            addTrackOut(*snap, activeIdx[ai], activeTracks[ai], trackBufs[ai], n);

        for (auto& mp : snap->midi)
        {
            if (! targets.has(mp.trackIdx, mp.track, snap->folderOf(mp.trackIdx)) || mp.isSilent()) continue;
            renderMidiTrack(mp, posStart, n);
            addTrackOut(*snap, mp.trackIdx, mp.track, midiBuf, n);
        }

        mixFolders(n);
        mixReverb(n);

        clickOn = clickPlays && snap->clickTrack != nullptr;
        if (clickOn) renderClick(snap->clickTrack, posStart, n);
    }

    if (! preFader)
    {
        if (eng.masterChain)
        {
            noMidi.clear();
            runInserts(*eng.masterChain, mix, noMidi, &head);
        }
        mix.applyGain(eng.masterGain.load());
    }
    if (clickOn) addStereo(mix, clickBuf, n, clickGains);   // 再生と同じく、マスターは通さない
    firstBlock = false;
}

void AudioEngine::OfflineRender::collectActiveTracks(const PlaybackSnapshot& snap)
{
    activeIdx.clear();
    activeTracks.clear();
    for (auto& [ti, t] : snap.clipTracks)
        if (targets.has(ti, t, snap.folderOf(ti)))
        {
            activeIdx.push_back(ti);
            activeTracks.push_back(t);
        }

    while (trackBufs.size() < activeIdx.size())
    {
        trackBufs.emplace_back(2, blockSize);
        scratchBufs.emplace_back(2, blockSize);
    }
}

// クリップの読み出し → INS → 遅延補正。トラックごとに独立しているので複数のコアに分ける
void AudioEngine::OfflineRender::renderAudioTracks(PlaybackSnapshot& snap, double posStart, int n)
{
    struct Job { OfflineRender& self; PlaybackSnapshot& snap; double posStart; int n; } job { *this, snap, posStart, n };
    const AudioWorkerPool::JobFn runJob = [](void* p, int ai)
    {
        auto& j = *static_cast<Job*>(p);
        j.self.renderAudioTrack(j.snap, ai, j.posStart, j.n);
    };

    const int count = (int) activeIdx.size();
    if (pool.getNumWorkers() > 0 && count >= kMinTracksForThreads)
        pool.parallelFor(count, runJob, &job);
    else
        for (int ai = 0; ai < count; ++ai) runJob(&job, ai);
}

// 並列に呼ばれる。触るのはこのトラックだけのもの (自分のバッファ・遅延ライン・チェーン・reader)
void AudioEngine::OfflineRender::renderAudioTrack(PlaybackSnapshot& snap, int ai, double posStart, int n)
{
    auto& buf = trackBufs[(size_t) ai];
    const int ti = activeIdx[(size_t) ai];
    buf.setSize(2, n, false, false, true);
    buf.clear();

    eng.renderTrackClips(snap, ti, buf, scratchBufs[(size_t) ai], posStart, n, /*allowStreaming*/ false);
    if (auto* r = snap.rendererOf(ti)) r->renderBlockOffline(buf, n, &head);

    if (! preFader)
    {
        juce::MidiBuffer none;
        runInserts(activeTracks[(size_t) ai]->getPluginChain(), buf, none, &head);
    }
    eng.applyTrackDelay(trackDelays, ti, buf, n);
}

// 内蔵シンセが ON ならその音、OFF なら MIDI を INS (VST 音源) に渡して鳴らす。結果は midiBuf
void AudioEngine::OfflineRender::renderMidiTrack(MidiPlayback& mp, double posStart, int n)
{
    auto& syn = synths[mp.trackIdx];
    if (syn == nullptr)
    {
        syn = std::make_unique<InternalSynth>();
        syn->prepareToPlay(sr, blockSize);
    }
    syn->setWaveform(mp.track->getSynthWaveform());

    midi.clear();
    if (firstBlock) addStateBefore(midi, mp.events, posStart);
    addBlockEvents(midi, mp.events, posStart, blockEnd, n, sr, mp.track->getTotalTransposeSemitones());

    midiBuf.setSize(2, n, false, false, true);
    midiBuf.clear();
    if (mp.track->isSynthEnabled()) syn->processBlock(midiBuf, midi);
    runInserts(mp.track->getPluginChain(), midiBuf, midi, &head);
    eng.applyTrackDelay(trackDelays, mp.trackIdx, midiBuf, n);
}

// Pre-Fader は波形そのまま (音量 / パン / リバーブ / フォルダのどれも通さない)
void AudioEngine::OfflineRender::addTrackOut(const PlaybackSnapshot& snap, int trackIdx, Track* track,
                                             const juce::AudioBuffer<float>& buf, int n)
{
    if (preFader) { addStereo(mix, buf, n, {}); return; }

    auto* dest = &mix;
    if (const auto* folder = snap.folderOf(trackIdx))
        for (auto& f : folders)
            if (f.track == folder) dest = &f.bus.begin(n);
    mixPostFader(track, buf, n, trackGains(track), *dest, send);
}

void AudioEngine::OfflineRender::mixFolders(int n)
{
    for (auto& f : folders)
    {
        if (! f.bus.fed) continue;
        f.bus.fed = false;
        noMidi.clear();
        runInserts(f.track->getPluginChain(), f.bus.buf, noMidi, &head);
        mixPostFader(f.track, f.bus.buf, n, trackGains(f.track), mix, send);
    }
}

// Rev を上げたトラックがある限り毎ブロック処理するので、クリップが終わった後の残響も乗る
void AudioEngine::OfflineRender::mixReverb(int n)
{
    if (! send.fed) return;
    send.fed = false;
    reverb.processStereo(send.buf.getWritePointer(0), send.buf.getWritePointer(1), n);
    addStereo(mix, send.buf, n, {});
}

void AudioEngine::OfflineRender::renderClick(Track* click, double posStart, int n)
{
    clickBuf.setSize(2, n, false, false, true);
    clickSynth.render(clickBuf.getWritePointer(0), n, sr, eng.clickBlockAt(posStart, cfg.get()), /*allowNew*/ true);
    noMidi.clear();
    finishClick(click, clickBuf, noMidi, &head, clickDelay, n);

    // クリックの基本の音量はトラックのゲイン × 0.5 (再生と同じ)
    const auto g = preFader ? PanGains{} : trackGains(click);
    clickGains = { g.l * 0.5f, g.r * 0.5f };
}

// 余分に描いた先頭 (totalSkip) を読み飛ばして、タイムラインの位置どおりに置く
void AudioEngine::OfflineRender::copyToOutput(juce::AudioBuffer<float>& out, int feedPos, int n) const
{
    const int skip  = juce::jmax(0, totalSkip - feedPos);
    const int dest  = feedPos + skip - totalSkip;
    const int count = juce::jmin(n - skip, totalSamples - dest);
    if (count <= 0) return;
    for (int ch = 0; ch < 2; ++ch) out.copyFrom(ch, dest, mix, ch, skip, count);
}
