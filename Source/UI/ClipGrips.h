// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "../Edit/ClipSelection.h"

struct TimelineScene;

// 波形クリップの、掴める所
enum class ClipGrip
{
    None, Move, Range,                                   // Range = 上半分のドラッグで範囲を選ぶ
    FadeIn, FadeOut, ResizeLeft, ResizeRight, StretchLeft, StretchRight,
    CrossfadeLeft, CrossfadeRight, CrossfadeCentre,
    Gain, GainPoint                                      // 左下の dB の表示 / 音量の線の点
};

namespace ClipGrips
{
    ClipGrip at(const TimelineScene&, const ClipRef&, int x, int y);

    // 重なりの X のうち、x で掴めるもの (無ければ grip = None)
    struct CrossfadeHit { AudioClip* left { nullptr }; AudioClip* right { nullptr }; ClipGrip grip { ClipGrip::None }; };
    CrossfadeHit crossfadeAt(const TimelineScene&, const ClipRef&, int x);
    // クロスフェードとして見せて掴めるようにするか (描く条件と掴む条件で共通)
    bool isCrossfade(const TimelineScene&, const AudioClip& left, const AudioClip& right);

    int   gainPointAt(const TimelineScene&, const ClipRef&, int x, int y);   // 音量の線の点の番号。無ければ -1
    float gainLineNorm(float dB);   // 音量の線の高さ (-1..1): 0dB = 中央、+12dB = 上端、-60dB (無音) = 下端

    // 意図して作ったクロスフェードとみなすフェードの長さ。約 30ms で作られるが、大きな時刻から引くと float の
    // 桁落ちで少し短くなるので、クリック防止のフェード (5〜10ms) と確実に区別できる 20ms にする
    inline constexpr double kCrossfadeFadeMinSecs { 0.020 };
}
