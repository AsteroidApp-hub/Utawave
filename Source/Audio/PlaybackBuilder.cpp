// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "PlaybackBuilder.h"
#include "ClipCover.h"
#include "FileStreamVoice.h"
#include "ZeroCrossing.h"
#include "../AppSettings.h"
#include "../MIDI/InternalSynth.h"
#include "../Tracks/MidiClip.h"
#include "../Tracks/TrackManager.h"
#include "../VST/PluginChain.h"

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
}

// 1 回分。1 つの役目 = 1 関数
struct PlaybackBuilder::Build
{
    using Clip = PlaybackSnapshot::Clip;
    using Midi = PlaybackSnapshot::Midi;

    Build(PlaybackBuilder& b, const Song& s)
        : own(b), song(s), tm(s.tracks), numTracks(s.tracks.getTrackCount()), rate(s.sampleRate), block(s.blockSize), previous(s.previous) {}

    std::shared_ptr<PlaybackSnapshot> run()
    {
        findClickTrack();
        collectClips();
        crossfadeOverlaps();
        hideCoveredParts();
        indexClips();
        attachRenderers();
        keepUsedReaders();
        snap->graveyard = std::move(own.removedClips);
        own.removedClips.clear();

        if (song.ready())
        {
            collectMidi();
            assignSynths();
            prepareChains();
            makeBuffers();
            makeFolderBuses();
            alignLatency();
            own.lastRate  = rate;
            own.lastBlock = block;
        }
        return snap;
    }

private:
    PlaybackBuilder& own;
    const Song&      song;
    TrackManager&    tm;
    const int        numTracks;
    const double     rate;
    const int        block;
    const std::shared_ptr<const PlaybackSnapshot> previous;
    std::shared_ptr<PlaybackSnapshot> snap { std::make_shared<PlaybackSnapshot>() };

    // ── クリップ ──

    void findClickTrack()
    {
        for (int ti = 0; ti < numTracks && snap->clickTrack == nullptr; ++ti)
            if (auto* t = tm.getTrack(ti); t->isClickTrack()) snap->clickTrack = t;
    }

    // 前回開いたものがあれば流用する (再生中の編集のたびに開き直すと、一瞬止まって感じる)。
    // 同じファイルを使うクリップ (分割した録音など) でも共有し、開けるファイル数の上限に当たらないようにする
    std::shared_ptr<juce::AudioFormatReader> readerFor(const juce::String& key, const juce::File& file)
    {
        if (const auto it = own.readers.find(key); it != own.readers.end()) return it->second;
        std::shared_ptr<juce::AudioFormatReader> r(own.formats.createReaderFor(file));
        if (r != nullptr) own.readers.emplace(key, r);
        return r;
    }
    // 先読み。使わない設定の時や作れない時は nullptr (reader から直接読む)
    std::shared_ptr<FileStreamVoice> voiceFor(const juce::String& key, const juce::File& file)
    {
        if (! song.readAhead) return nullptr;
        if (const auto it = own.voices.find(key); it != own.voices.end()) return it->second;
        std::unique_ptr<juce::AudioFormatReader> ahead(own.formats.createReaderFor(file)), direct(own.formats.createReaderFor(file));
        if (ahead == nullptr || direct == nullptr) return nullptr;
        auto v = std::make_shared<FileStreamVoice>(std::move(ahead), std::move(direct), own.streaming);
        own.voices.emplace(key, v);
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

            for (auto& clip : lane->clips)
            {
                const auto key    = poolKey(ti, clip->getFile());
                const auto reader = readerFor(key, clip->getFile());
                if (reader == nullptr) continue;

                Clip pc;
                pc.trackIdx       = ti;
                pc.file           = clip->getFile();
                pc.sourceClip     = clip.get();
                pc.envelope       = std::make_shared<PlaybackSnapshot::GainEnvelope>(clip->getGainPoints());
                pc.sourceTrack    = track;
                pc.clipStart      = clip->getStartPosition();
                pc.clipEnd        = clip->getEndPosition();
                pc.fileOffset     = clip->getFileOffset();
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
        if (! song.settings.autoCrossfade || clips.size() < 2) return;
        std::sort(clips.begin(), clips.end(), [](const Clip& a, const Clip& b)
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
            if (song.settings.zeroCrossingFade)
            {
                fadeOut += ZeroCrossing::distance(a.reader.get(), a.fileOffset + durA - length, true);
                fadeIn  += ZeroCrossing::distance(b.reader.get(), b.fileOffset + length, false);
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

        std::vector<Clip> extra;   // 2 つ目以降の区間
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
                const Clip whole = first;
                const auto parts = ClipCover::visibleSegments(bounds, i);
                if (parts.empty()) first.clipEnd = whole.clipStart;
                for (size_t k = 0; k < parts.size(); ++k)
                {
                    Clip pc = whole;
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
        own.readers.clear();
        own.voices.clear();
        for (auto& pc : snap->clips)
        {
            const auto key = poolKey(pc.trackIdx, pc.file);
            own.readers.emplace(key, pc.reader);
            if (pc.voice) own.voices.emplace(key, pc.voice);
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
            Midi mp;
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
        const bool sameDevice = own.lastRate == rate && own.lastBlock == block;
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
    std::shared_ptr<InternalSynth> synthBefore(Midi& mp) const
    {
        // トラックで探す (番号は並べ替えや途中への追加でずれる)。clearPlayback の直後は一覧が空なので番号で引く
        const auto& old = previous->midi;
        const auto it = std::find_if(old.begin(), old.end(), [&](const Midi& m) { return m.track == mp.track; });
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
        prepareChain(song.master);
        for (int ti = 0; ti < numTracks; ++ti)
        {
            auto& chain = tm.getTrack(ti)->getPluginChain();
            song.onChain(chain);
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
            const int delay = tm.getTrack(ti)->isFolderTrack() ? 0 : slowest - latency[(size_t) ti];
            snap->trackDelays[(size_t) ti].prepare(delay, juce::jmax(1, slowest + block));
        }

        // 録音の位置補正・クリック・再生バーの表示が同じ値を使う
        snap->totalLatency = slowest + song.master.getTotalLatencySamples();
        if (snap->clickTrack == nullptr) return;
        const int delay = juce::jmax(0, snap->totalLatency - snap->clickTrack->getPluginChain().getTotalLatencySamples());
        snap->clickDelay.prepare(delay, delay + juce::jmax(1, block));
    }
};

PlaybackBuilder::PlaybackBuilder(juce::AudioFormatManager& f) : formats(f) { streaming.startThread(); }
PlaybackBuilder::~PlaybackBuilder() { shutDown(); }

std::shared_ptr<PlaybackSnapshot> PlaybackBuilder::build(const Song& song) { return Build(*this, song).run(); }

void PlaybackBuilder::keepUntilUnused(std::vector<std::unique_ptr<AudioClip>>&& clips)
{
    for (auto& c : clips)
        if (c) removedClips.push_back(std::move(c));
}

// 預かったクリップもここで手放す。クリップの波形は TrackManager のものを使っているので、それより先に消す
void PlaybackBuilder::shutDown()
{
    removedClips.clear();
    readers.clear();
    voices.clear();   // 先読みの片付けは、スレッドが動いている間に行う
    streaming.stopThread(2000);
}
