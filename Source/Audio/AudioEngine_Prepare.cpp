// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 再生の準備: 曲の今の中身から、音声処理 (audio thread) が読むスナップショットを 1 つ作って公開する。
// 再生開始のほか、再生中に編集するたびに呼ばれる。すべて message thread で行い、公開するまで
// 誰にも見えないので、ここではロックも確保も自由にしてよい。1 つの役目 = 1 関数。

#include "AudioEngine.h"
#include "ClipCover.h"
#include "FileStreamVoice.h"
#include "../MIDI/InternalSynth.h"
#include "../Tracks/AudioClip.h"
#include "../Tracks/MidiClip.h"
#include "../Tracks/TrackManager.h"
#include "../VST/PluginChain.h"
#include <unordered_map>

namespace
{
    // 音声を読む部品の共有の単位 = (トラック, ファイル)。トラックごとに別のスレッドが描くため、
    // 同じファイルでもトラックが違えば分ける (読み位置と先読みが競合する)
    juce::String poolKey(int trackIdx, const juce::File& file)
    {
        return juce::String(trackIdx) + "\n" + file.getFullPathName();
    }

    // 再生に使うレーンのクリップ (テイクのソロがあればそのテイク、無ければ Lane 0)
    Lane* playLane(Track& track)
    {
        return track.getLaneCount() > 0 ? track.getLane(track.getPlayLaneIndex()) : nullptr;
    }

    // near から range サンプルの間で、波形が 0 をまたぐ位置 (無ければ near)
    juce::int64 findZeroCrossing(juce::AudioFormatReader* reader, juce::int64 nearSample, juce::int64 range, bool backward)
    {
        if (reader == nullptr || range <= 0) return nearSample;
        const int n = (int) juce::jmin((juce::int64) 512, range);
        juce::AudioBuffer<float> buf(1, n);
        buf.clear();
        const auto start = backward ? juce::jmax((juce::int64) 0, nearSample - range) : nearSample;
        reader->read(&buf, 0, n, start, true, false);

        const int step = backward ? -1 : 1, first = backward ? n - 1 : 0;
        for (int i = first + step; i >= 0 && i < n; i += step)
        {
            const float prev = buf.getSample(0, i - step), curr = buf.getSample(0, i);
            if ((prev <= 0.0f && curr > 0.0f) || (prev > 0.0f && curr <= 0.0f)) return start + (backward ? i + 1 : i);
        }
        return nearSample;
    }
}

struct AudioEngine::PlaybackPreparation
{
    PlaybackPreparation(AudioEngine& e, TrackManager& t)
        : eng(e), tm(t), numTracks(t.getTrackCount()), rate(e.currentSampleRate), block(e.currentBufferSize)
    {
        const juce::SpinLock::ScopedLockType l(eng.snapshotLock);
        previous = eng.activeSnapshot;
    }

    std::shared_ptr<PlaybackSnapshot> run()
    {
        findClickTrack();
        collectClips();
        crossfadeOverlaps();
        hideCoveredParts();
        indexClips();
        attachRenderers();
        keepUsedReaders();
        // 破棄系の編集で外されたクリップを延命する。前のスナップショットがまだ指しているため、
        // それより後に片付くこのスナップショットに持たせる
        snap->graveyard = std::move(eng.pendingGraveyard);
        eng.pendingGraveyard.clear();

        if (rate > 0.0 && block > 0)   // 機器が動いていなければ、動き出した時にもう一度呼ばれる
        {
            collectMidi();
            assignSynths();
            eng.lastBlockPosEnd.store(-1.0, std::memory_order_relaxed);
            prepareChains();
            makeBuffers();
            makeFolderBuses();
            alignLatency();
            eng.snapshotPreparedSr    = rate;
            eng.snapshotPreparedBlock = block;
        }
        return snap;
    }

private:
    AudioEngine& eng;
    TrackManager& tm;
    const int numTracks;
    const double rate;
    const int block;
    std::shared_ptr<PlaybackSnapshot> previous, snap { std::make_shared<PlaybackSnapshot>() };

    // ── クリップ ──

    // CLICK トラックの音量とミュートは、メトロノームの設定になる
    void findClickTrack()
    {
        for (int ti = 0; ti < numTracks; ++ti)
        {
            auto* track = tm.getTrack(ti);
            if (! track->isClickTrack()) continue;
            snap->clickTrack = track;
            eng.metronomeVolume.store(juce::Decibels::decibelsToGain(track->getVolume()) * 0.5f);   // 0.5 = クリックの基本音量
            eng.metronomeEnabled.store(! track->isMuted());
            return;
        }
    }

    // 前回開いたものがあれば流用する (再生中の編集のたびに開き直すと、一瞬止まって感じる)。
    // 同じファイルを使うクリップ (分割した録音など) でも共有し、開けるファイル数の上限に当たらないようにする
    std::shared_ptr<juce::AudioFormatReader> readerFor(const juce::String& key, const juce::File& file)
    {
        if (const auto it = eng.readerPool.find(key); it != eng.readerPool.end()) return it->second;
        std::shared_ptr<juce::AudioFormatReader> r(eng.formatManager.createReaderFor(file));
        if (r != nullptr) eng.readerPool.emplace(key, r);
        return r;
    }
    // 先読み。使わない設定の時や作れない時は nullptr (reader から直接読む)
    std::shared_ptr<FileStreamVoice> voiceFor(const juce::String& key, const juce::File& file)
    {
        if (! eng.diskStreamingEnabled.load()) return nullptr;
        if (const auto it = eng.voicePool.find(key); it != eng.voicePool.end()) return it->second;
        std::unique_ptr<juce::AudioFormatReader> ahead(eng.formatManager.createReaderFor(file)), direct(eng.formatManager.createReaderFor(file));
        if (ahead == nullptr || direct == nullptr) return nullptr;
        auto v = std::make_shared<FileStreamVoice>(std::move(ahead), std::move(direct), eng.streamThread);
        eng.voicePool.emplace(key, v);
        return v;
    }

    // ミュートとソロは再生中に切り替えられるよう、ここでは除かない
    void collectClips()
    {
        for (int ti = 0; ti < numTracks; ++ti)
        {
            auto* track = tm.getTrack(ti);
            // フォルダはまとめ役。万一クリップがあっても鳴らさない (プラグインを 2 回通すことになる)
            if (track->isClickTrack() || track->isFolderTrack()) continue;
            auto* lane = playLane(*track);
            if (lane == nullptr) continue;

            const float trackGain = juce::Decibels::decibelsToGain(track->getVolume());
            for (auto& clip : lane->clips)
            {
                const auto key    = poolKey(ti, clip->getFile());
                const auto reader = readerFor(key, clip->getFile());
                if (reader == nullptr) continue;

                PlaybackClip pc;
                pc.trackIdx       = ti;
                pc.file           = clip->getFile();
                pc.sourceClip     = clip.get();
                pc.envelope       = std::make_shared<GainEnvelope>(clip->getGainPoints());
                pc.sourceTrack    = track;
                pc.clipStart      = clip->getStartPosition();
                pc.clipEnd        = clip->getEndPosition();
                pc.fileOffset     = clip->getFileOffset();
                pc.trackGain      = trackGain;
                pc.gain           = trackGain * clip->getGain();
                pc.fadeInSecs     = (float) clip->getFadeInSecs();
                pc.fadeOutSecs    = (float) clip->getFadeOutSecs();
                pc.fileSampleRate = reader->sampleRate;
                pc.reader         = reader;
                pc.voice          = voiceFor(key, clip->getFile());
                pc.externallyRendered = clip->getAra().isRendered() && track->getClipRenderer() != nullptr;
                snap->clips.push_back(std::move(pc));
            }
        }
    }

    // 自動クロスフェード (設定)。重なった隣どうしに、再生の間だけフェードを付ける。クリップ自体の値は変えない
    // (書き戻すと元に戻せず、再生のたびに伸びていく)
    void crossfadeOverlaps()
    {
        auto& clips = snap->clips;
        if (! eng.appSettings.autoCrossfade || clips.size() < 2) return;
        std::sort(clips.begin(), clips.end(), [](const PlaybackClip& a, const PlaybackClip& b)
                  { return a.trackIdx != b.trackIdx ? a.trackIdx < b.trackIdx : a.clipStart < b.clipStart; });

        for (size_t i = 0; i + 1 < clips.size(); ++i)
        {
            auto& a = clips[i];
            auto& b = clips[i + 1];
            const double overlap = a.clipEnd - b.clipStart;
            // 分割しただけの、続きの音どうしには付けない
            if (a.trackIdx != b.trackIdx || a.sameContinuousAs(b) || overlap < 0.001) continue;

            const double durA = a.clipEnd - a.clipStart, durB = b.clipEnd - b.clipStart;
            const double length = juce::jmax(0.001, juce::jmin(overlap, durA * 0.5, durB * 0.5));
            double fadeOut = length, fadeIn = length;
            if (eng.appSettings.zeroCrossingFade && a.reader && b.reader)
            {
                const auto endA = (juce::int64) ((a.fileOffset + durA) * a.fileSampleRate);
                fadeOut += juce::jmax(0.0, (double) (endA - findZeroCrossing(a.reader.get(), endA, (juce::int64) (length * a.fileSampleRate), true)) / a.fileSampleRate);
                const auto startB = (juce::int64) (b.fileOffset * b.fileSampleRate);
                fadeIn  += juce::jmax(0.0, (double) (findZeroCrossing(b.reader.get(), startB, (juce::int64) (length * b.fileSampleRate), false) - startB) / b.fileSampleRate);
            }
            a.fadeOutSecs = juce::jmin((float) durA, juce::jmax(a.fadeOutSecs, (float) fadeOut));
            b.fadeInSecs  = juce::jmin((float) durB, juce::jmax(b.fadeInSecs,  (float) fadeIn));
        }
    }

    // 手前のクリップ (並びの後ろ) に覆われた部分は鳴らさない。1 つのクリップが複数に分かれることもある
    void hideCoveredParts()
    {
        auto& clips = snap->clips;
        std::unordered_map<const AudioClip*, size_t> indexOf;
        for (size_t i = 0; i < clips.size(); ++i) indexOf[clips[i].sourceClip] = i;

        std::vector<PlaybackClip> extra;   // 2 つ目以降の区間
        for (int ti = 0; ti < numTracks; ++ti)
        {
            auto* lane = playLane(*tm.getTrack(ti));
            if (lane == nullptr || lane->clips.size() < 2) continue;

            std::vector<ClipCover::Clip> bounds;
            for (auto& c : lane->clips)
            {
                const auto it = indexOf.find(c.get());   // 自動クロスフェードの分を含むフェードを使う
                const auto* pc = it != indexOf.end() ? &clips[it->second] : nullptr;
                bounds.push_back({ c->getStartPosition(), c->getEndPosition(),
                                   pc != nullptr ? (double) pc->fadeInSecs  : c->getFadeInSecs(),
                                   pc != nullptr ? (double) pc->fadeOutSecs : c->getFadeOutSecs() });
            }
            for (size_t i = 0; i < lane->clips.size(); ++i)
            {
                const auto it = indexOf.find(lane->clips[i].get());
                if (it == indexOf.end()) continue;
                auto& first = clips[it->second];
                const PlaybackClip whole = first;
                const auto parts = ClipCover::visibleSegments(bounds, i);
                if (parts.empty()) first.clipEnd = whole.clipStart;
                for (size_t k = 0; k < parts.size(); ++k)
                {
                    PlaybackClip pc = whole;
                    pc.skippedLeft  = parts[k].start - whole.clipStart;
                    pc.skippedRight = whole.clipEnd - parts[k].end;
                    pc.clipStart    = parts[k].start;
                    pc.clipEnd      = parts[k].end;
                    pc.fileOffset  += pc.skippedLeft;
                    pc.cutLeft      = parts[k].cutLeft;
                    pc.cutRight     = parts[k].cutRight;
                    if (k == 0) first = std::move(pc);
                    else        extra.push_back(std::move(pc));
                }
            }
        }
        for (auto& pc : extra) clips.push_back(std::move(pc));
    }

    // トラック番号からクリップを引けるようにする
    void indexClips()
    {
        snap->clipsByTrack.assign((size_t) numTracks, {});
        for (int i = 0; i < (int) snap->clips.size(); ++i)
        {
            const auto& pc = snap->clips[(size_t) i];
            auto& list = snap->clipsByTrack[(size_t) pc.trackIdx];
            if (list.empty()) snap->clipTracks.emplace_back(pc.trackIdx, pc.sourceTrack);
            list.push_back(i);
        }
    }

    // ARA (Melodyne など) の再生役
    void attachRenderers()
    {
        snap->clipRenderers.assign((size_t) numTracks, nullptr);
        for (int ti = 0; ti < numTracks; ++ti)
            if (auto r = tm.getTrack(ti)->getClipRenderer())
            {
                if (rate > 0.0 && block > 0) r->prepareIfNeeded(rate, block);
                snap->clipRenderers[(size_t) ti] = std::move(r);
            }
    }

    // 使ったものだけを次回のために残し、もう使わないファイルは閉じる
    void keepUsedReaders()
    {
        eng.readerPool.clear();
        eng.voicePool.clear();
        for (auto& pc : snap->clips)
        {
            const auto key = poolKey(pc.trackIdx, pc.file);
            eng.readerPool.emplace(key, pc.reader);
            if (pc.voice) eng.voicePool.emplace(key, pc.voice);
        }
    }

    // ── MIDI ──

    // クリップの無い MIDI トラックも入れる (MIDI キーボードで弾けるように)
    void collectMidi()
    {
        for (int ti = 0; ti < numTracks; ++ti)
        {
            auto* t = tm.getTrack(ti);
            if (! t->isMidiTrack()) continue;
            MidiPlayback mp;
            mp.trackIdx = ti;
            mp.track    = t;
            for (int i = 0; i < t->getMidiClipCount(); ++i)
                if (auto* clip = t->getMidiClip(i)) clip->appendPlayableEvents(mp.events, clip->getStartPosition());
            MidiNotes::sortForPlayback(mp.events);
            mp.lastTranspose = t->getTotalTransposeSemitones();
            snap->midi.push_back(std::move(mp));
        }
    }

    // 内蔵シンセ。鳴っている音を止めないよう、同じトラックが前に使っていたものを持ち越す
    void assignSynths()
    {
        const bool sameDevice = eng.snapshotPreparedSr == rate && eng.snapshotPreparedBlock == block;
        snap->synths.resize((size_t) numTracks);
        for (auto& mp : snap->midi)
        {
            auto& synth = snap->synths[(size_t) mp.trackIdx];
            if (sameDevice && previous != nullptr) synth = synthBefore(mp);
            if (synth != nullptr) continue;
            synth = std::make_shared<InternalSynth>();
            synth->prepareToPlay(rate, block);
            synth->setWaveform(mp.track->getSynthWaveform());
        }
    }
    std::shared_ptr<InternalSynth> synthBefore(MidiPlayback& mp) const
    {
        // トラックで探す (番号は並べ替えや途中への追加でずれる)。clearPlayback の直後は一覧が空なので番号で引く
        const auto& old = previous->midi;
        const auto it = std::find_if(old.begin(), old.end(), [&](const MidiPlayback& m) { return m.track == mp.track; });
        const int idx = it != old.end() ? it->trackIdx : old.empty() ? mp.trackIdx : -1;
        if (idx < 0 || idx >= (int) previous->synths.size() || previous->synths[(size_t) idx] == nullptr) return nullptr;
        // 鳴っている音の移調も引き継ぐ (でないと、移調を変えた時に前の高さのまま鳴り続ける)
        if (it != old.end()) mp.lastTranspose = it->lastTranspose;
        return previous->synths[(size_t) idx];
    }

    // ── プラグインと、音を受け渡す場所 ──

    // もう準備できているものは触らない。準備し直すとプラグインの残響などが消え、その間は全トラックの音が止まる
    void prepareChain(PluginChain& chain) const
    {
        if (! chain.isPreparedFor(rate, block)) chain.prepareToPlay(rate, block);
    }
    void prepareChains()
    {
        prepareChain(*eng.masterChain);
        for (int ti = 0; ti < numTracks; ++ti)
        {
            auto& chain = tm.getTrack(ti)->getPluginChain();
            eng.wireChainLatencyCallback(chain);
            prepareChain(chain);
        }
    }

    // トラックごとに分ける (複数のスレッドが同時に描くため)
    void makeBuffers()
    {
        for (auto* list : { &snap->trackBuffers, &snap->clipScratch })
        {
            list->resize((size_t) numTracks);
            for (auto& b : *list) b.setSize(2, block, false, false, true);
        }
    }

    void makeFolderBuses()
    {
        snap->folderBusOfTrack.assign((size_t) numTracks, -1);
        snap->folderOfTrack.assign((size_t) numTracks, nullptr);
        for (int ti = 0; ti < numTracks; ++ti)
            if (auto* t = tm.getTrack(ti); t->isFolderTrack())
            {
                PlaybackSnapshot::FolderBus fb;
                fb.trackIdx = ti;
                fb.track    = t;
                fb.bus.buf.setSize(2, block, false, false, true);
                snap->folderBuses.push_back(std::move(fb));
            }
        for (int ti = 0; ti < numTracks; ++ti)
        {
            auto* t = tm.getTrack(ti);
            for (int bi = 0; bi < (int) snap->folderBuses.size() && ! t->isFolderTrack(); ++bi)
                if (snap->folderBuses[(size_t) bi].track == t->getFolderParent())
                {
                    snap->folderBusOfTrack[(size_t) ti] = bi;
                    snap->folderOfTrack[(size_t) ti]    = t->getFolderParent();
                }
        }
    }

    // プラグインの遅れを揃える: いちばん遅いトラックに、他のトラックを合わせて遅らせる。
    // フォルダの中のトラックは、フォルダのプラグインの分も数える (フォルダ自身は遅らせない)
    void alignLatency()
    {
        std::vector<int> latency((size_t) numTracks, 0);
        int slowest = 0;
        for (int ti = 0; ti < numTracks; ++ti)
        {
            auto* t = tm.getTrack(ti);
            if (t->isFolderTrack()) continue;
            int n = t->getPluginChain().getTotalLatencySamples();
            if (auto& r = snap->clipRenderers[(size_t) ti]) n += r->getLatencySamples();
            if (auto* folder = snap->folderOfTrack[(size_t) ti]) n += folder->getPluginChain().getTotalLatencySamples();
            latency[(size_t) ti] = n;
            slowest = juce::jmax(slowest, n);
        }

        snap->trackDelays.resize((size_t) numTracks);
        for (int ti = 0; ti < numTracks; ++ti)
        {
            auto& d = snap->trackDelays[(size_t) ti];
            d.delaySamples = tm.getTrack(ti)->isFolderTrack() ? 0 : slowest - latency[(size_t) ti];
            d.buf.setSize(2, juce::jmax(1, slowest + block), false, true, true);
            d.writePos = 0;
        }

        // 再生全体の遅れ (録音の位置補正・クリック・再生バーの表示が同じ値を使う)
        const int total = slowest + eng.masterChain->getTotalLatencySamples();
        eng.playbackLatencySamples.store(total);
        if (snap->clickTrack != nullptr)
        {
            auto& d = snap->clickDelay;
            d.delaySamples = juce::jmax(0, total - snap->clickTrack->getPluginChain().getTotalLatencySamples());
            d.buf.setSize(2, d.delaySamples + juce::jmax(1, block), false, true, true);
        }
    }
};

void AudioEngine::preparePlayback(TrackManager& tm)
{
    lastTrackManager = &tm;
    playbackDirty.store(false);
    meterTrackCount.store(juce::jmin(tm.getTrackCount(), kMaxTracksMeters));
    // 前のスナップショットが指すクリップはまだ生きているので、手放すのを待たなくてよい
    // (待つのは、クリップやトラックを消す前に呼ぶ clearPlayback だけ)
    publishSnapshot(PlaybackPreparation(*this, tm).run());
}
