// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "PlaybackSnapshot.h"
#include <functional>
#include <unordered_map>

struct AppSettings;
class PluginChain;
class TrackManager;

/** 曲の今の中身から、再生と書き出しが読む PlaybackSnapshot を作る。再生を始める時と、再生中に編集するたびに呼ぶ。
    すべて画面のスレッドで行い、公開するまで誰にも見えないので、ここではロックも確保も自由にしてよい。
    開いた音声ファイル・先読み・鳴っている内蔵シンセは、次に作る時へ引き継ぐ。 */
class PlaybackBuilder
{
public:
    explicit PlaybackBuilder(juce::AudioFormatManager&);
    ~PlaybackBuilder();

    struct Song
    {
        TrackManager&      tracks;
        const AppSettings& settings;
        PluginChain&       master;
        double             sampleRate;       // 0 = 機器が動いていない (動き出した時にもう一度作る)
        int                blockSize;
        bool               readAhead;        // 先読み (設定)
        std::shared_ptr<const PlaybackSnapshot> previous;
        std::function<void(PluginChain&)>       onChain;   // 使うプラグインの並びごとに 1 回
        bool ready() const { return sampleRate > 0.0 && blockSize > 0; }
    };
    std::shared_ptr<PlaybackSnapshot> build(const Song&);

    // 編集で外されたクリップを、次に作るスナップショットまで預かる
    void keepUntilUnused(std::vector<std::unique_ptr<AudioClip>>&&);
    size_t getNumKept() const { return removedClips.size(); }
    void shutDown();                         // 音のスレッドが止まり、スナップショットを手放した後に呼ぶ

private:
    struct Build;

    juce::AudioFormatManager& formats;
    juce::TimeSliceThread     streaming { "uta-disk-stream" };       // 先読み。voices より後に消える
    // (トラック, ファイル) ごと
    std::unordered_map<juce::String, std::shared_ptr<juce::AudioFormatReader>> readers;
    std::unordered_map<juce::String, std::shared_ptr<FileStreamVoice>>         voices;
    std::vector<std::unique_ptr<AudioClip>> removedClips;
    double lastRate  { 0.0 };                // 前に作った時の機器 (変わっていなければ、シンセを使い続ける)
    int    lastBlock { 0 };
};
