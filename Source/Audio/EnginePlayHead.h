// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "../AppSettings.h"
#include <atomic>
#include <cmath>

// ループ範囲。画面が決めて、音のスレッドが読む
struct LoopRange
{
    std::atomic<bool>   active { false };
    std::atomic<double> start  { 0.0 }, end { 0.0 };
    std::atomic<int>    wraps  { 0 };          // 折り返した回数 (ループ録音をテイクに分けるため)
};

/** 再生位置・テンポ・拍子・ループ範囲をプラグインへ伝える。これが無いと、テンポに合わせるディレイや、
    取り込んだ音を曲の位置に合わせるプラグイン (Melodyne など) が正しく動かない。
    ブロックの先頭で 1 回 update し、そのブロックで動くプラグイン全部が同じ位置を見る。
    同じスレッドから順に使うので、待ち合わせは要らない (書き出しは自分のものを持つ)。 */
class EnginePlayHead : public juce::AudioPlayHead
{
public:
    void update(double posSecs, double sampleRate, const AppSettings& song, bool playing, bool recording, const LoopRange* loop)
    {
        int bar = 1, beat = 1, tsNum = 4, tsDen = 4;
        song.barAndBeatAtTime(posSecs, bar, beat);
        song.getMeterAtBar(bar, tsNum, tsDen);
        const double beats = song.beatsAtTime(posSecs);   // 1 拍 = 四分音符

        PositionInfo info;
        info.setTimeInSamples((juce::int64) std::llround(posSecs * sampleRate));
        info.setTimeInSeconds(posSecs);
        info.setBpm(song.bpmAtTime(posSecs));
        info.setPpqPosition(beats);
        info.setPpqPositionOfLastBarStart(std::floor(beats + TempoMap::kBeatTouch) - (double) (beat - 1));
        info.setTimeSignature(TimeSignature { tsNum, tsDen });
        info.setIsPlaying(playing);
        info.setIsRecording(recording);
        const bool looping = loop != nullptr && loop->active.load();
        info.setIsLooping(looping);
        if (looping) info.setLoopPoints(LoopPoints { song.beatsAtTime(loop->start.load()), song.beatsAtTime(loop->end.load()) });
        current = info;
    }

    juce::Optional<PositionInfo> getPosition() const override { return current; }

private:
    PositionInfo current;
};
