// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "DelayLine.h"
#include "ExternalClipRenderer.h"
#include "MixBus.h"
#include "../Tracks/AudioClip.h"

class FileStreamVoice;
class InternalSynth;
class Track;

/** 再生と書き出しが読む、曲の中身の写し。PlaybackBuilder が作り、公開した後は形を変えない。
    バッファと遅延ラインの中身だけは、音のスレッドが毎ブロック書く (書き出しは自分のものを使う)。
    トラックとクリップを指しているので、それらを消す時は AudioEngine::clearPlayback / deferClipDestruction を通す。 */
struct PlaybackSnapshot
{
    // クリップの音量カーブ。編集中の配列を直接読ませると、ポイントを足した瞬間に解放済みのメモリを読むので、
    // 写しを作って差し替える。古い写しは、スナップショットごと解放されるまで残す (kept は画面のスレッドだけが触る)
    struct GainEnvelope
    {
        using Points = std::vector<GainPoint>;
        explicit GainEnvelope(const Points& p) { publish(p); }
        void publish(const Points& p)
        {
            kept.push_back(std::make_unique<const Points>(p));
            current.store(kept.back().get(), std::memory_order_release);
        }
        void follow(const Points& now);      // 変わっていれば差し替える
        std::atomic<const Points*> current { nullptr };
        std::vector<std::unique_ptr<const Points>> kept;
    };

    struct Clip
    {
        int          trackIdx       { 0 };
        juce::File   file;
        AudioClip*   sourceClip     { nullptr };   // 音量とフェードの形は、再生中に動かしてもすぐ効くように毎回読む
        Track*       sourceTrack    { nullptr };
        std::shared_ptr<GainEnvelope> envelope;
        double       clipStart      { 0.0 };
        double       clipEnd        { 0.0 };
        double       fileOffset     { 0.0 };
        // 手前のクリップに覆われて切り落とした長さ (音量カーブとフェードは、元のクリップの端が基準)
        double       skippedLeft    { 0.0 };
        double       skippedRight   { 0.0 };
        bool         cutLeft        { false };
        bool         cutRight       { false };
        float        fadeInSecs     { 0.0f };
        float        fadeOutSecs    { 0.0f };
        double       fileSampleRate { 48000.0 };
        // 同じトラックで同じファイルを使うクリップどうしで共有する。読むのは 1 つのスレッドだけ
        std::shared_ptr<juce::AudioFormatReader> reader;
        std::shared_ptr<FileStreamVoice>         voice;    // 先読み。無ければ reader から直接読む
        bool externallyRendered { false };                 // ARA のプラグインが鳴らす

        // 分割しただけの、続いた音どうしか (自動クロスフェードを付けない)
        bool sameContinuousAs(const Clip& o) const
        {
            return file == o.file && std::abs((fileOffset - clipStart) - (o.fileOffset - o.clipStart)) < 0.010;
        }
    };

    struct Midi
    {
        int    trackIdx { -1 };
        Track* track    { nullptr };
        std::vector<juce::MidiMessage> events;     // 時刻 = 曲の中の秒 (昇順)
        int    lastTranspose { 0 };                // 再生中に移調を変えたことに気付くため
        bool   isSilent() const;                   // 処理しても何も鳴らない
    };

    // フォルダ。中のトラックの音 (音量とパンの後) を集めて、フォルダの INS と音量を通す
    struct FolderBus
    {
        int    trackIdx { -1 };
        Track* track    { nullptr };
        MixBus bus;
    };

    std::vector<Clip>                clips;
    std::vector<std::vector<int>>    clipsByTrack;     // トラック番号 → clips の番号
    std::vector<std::pair<int, Track*>> clipTracks;    // クリップのあるトラック (CLICK とフォルダは入らない)
    std::vector<Midi>                midi;
    std::vector<std::shared_ptr<InternalSynth>>        synths;          // ここから下の一覧は、番号 = トラック番号
    std::vector<std::shared_ptr<ExternalClipRenderer>> clipRenderers;   // ARA の再生役。外した後も、回収まで生かす
    std::vector<juce::AudioBuffer<float>> trackBuffers, clipScratch;    // 同時に描くので、トラックごとに分ける
    std::vector<DelayLine>           trackDelays;      // プラグインの先読みで遅れるトラックに揃える
    std::vector<int>                 folderBusOfTrack; // folderBuses の番号 (−1 = フォルダの外)
    std::vector<Track*>              folderOfTrack;
    std::vector<FolderBus>           folderBuses;      // トラック順 (足す順番を決めておく)
    DelayLine                        clickDelay;       // クリックはマスターを通さないので、その分も遅らせる
    Track*                           clickTrack { nullptr };
    int                              totalLatency { 0 };   // 再生全体の遅れ (トラックの最大 + マスター)
    // 編集で外されたクリップ。前のスナップショットがまだ指しているので、それより後に片付くここで持つ
    std::vector<std::unique_ptr<AudioClip>> graveyard;

    // 番号から引く。無ければ nullptr
    Track*                folderOf(int trackIdx) const noexcept;
    FolderBus*            busOf(int trackIdx) noexcept;
    InternalSynth*        synthOf(int trackIdx) const noexcept;
    const Midi*           midiOf(int trackIdx) const noexcept;
    ExternalClipRenderer* rendererOf(int trackIdx) const noexcept;
    bool                  hasBuffer(int trackIdx) const noexcept;
    juce::AudioBuffer<float>& silentBuffer(int trackIdx, int numSamples);   // 作業用のバッファを空にして返す (確保しない)
    void                  delayTrack(int trackIdx, juce::AudioBuffer<float>&, int numSamples);
    // 音声 / MIDI / CLICK / フォルダのどれかがソロか (アプリの音は含まない)
    bool                  anySoloed() const noexcept;
    void                  stopAllNotes();                                   // 内蔵シンセ

    // クリップの音を足す時の条件
    struct Reading
    {
        double sampleRate;
        double muteFrom;     // 録音中: 録るトラックに元からあったクリップは、ここから先を鳴らさない (していなければ無限大)
        bool   ahead;        // 先読みを使う。先読みの読み手は音のスレッドだけの決まりなので、書き出しでは使わない
    };
    // トラックのクリップの音を dest へ足す (クリップの音量とフェードまで)。ARA が鳴らすクリップは飛ばす。
    // scratch は読み出しに使う一時バッファ
    void addClips(int trackIdx, juce::AudioBuffer<float>& dest, juce::AudioBuffer<float>& scratch,
                  double posStart, int numSamples, const Reading&) const;

private:
    static void addClip(const Clip&, juce::AudioBuffer<float>& dest, juce::AudioBuffer<float>& scratch,
                        double posStart, int numSamples, const Reading&);
};
