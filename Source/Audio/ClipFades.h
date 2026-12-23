// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave
#pragma once
#include "../Tracks/AudioClip.h"

// クリップの両端のフェードの音量 (再生・書き出し・クリップの結合で共通)。
// 前面のクリップに一部を覆われて切られた時も、フェードは元のクリップの端を基準にした形のまま
// (画面に描かれている線のとおり) 掛け、切れ目にはプチッと鳴らない程度の短いフェードを足す。
struct ClipFades
{
    static constexpr double kCutSecs = 0.010;

    double fadeIn { 0.0 }, fadeOut { 0.0 };         // 元のクリップのフェード
    double skippedIn { 0.0 }, skippedOut { 0.0 };   // 鳴らす区間の外に切り落とした長さ
    bool   cutLeft { false }, cutRight { false };
    FadeCurve inCurve { FadeCurve::Linear }, outCurve { FadeCurve::Linear };

    double cutIn()  const { return cutLeft  ? juce::jmin(fadeIn,  kCutSecs) : 0.0; }
    double cutOut() const { return cutRight ? juce::jmin(fadeOut, kCutSecs) : 0.0; }

    // 鳴らす区間 (長さ dur) の [a, b] にフェードが掛かるか
    bool touches(double a, double b, double dur) const
    {
        return a < juce::jmax(fadeIn - skippedIn, cutIn()) || b > dur - juce::jmax(fadeOut - skippedOut, cutOut());
    }

    // 鳴らす区間の先頭から pos 秒の音量
    float gainAt(double pos, double dur) const
    {
        float g = 1.0f;
        auto apply = [&g] (double t, double len, FadeCurve curve)
        { if (len > 0.0 && t < len) g *= AudioClip::applyFadeCurve((float) (t / len), curve); };
        apply(pos + skippedIn, fadeIn, inCurve);
        apply(dur - pos + skippedOut, fadeOut, outCurve);
        if (cutLeft)  apply(pos,       cutIn(),  inCurve);
        if (cutRight) apply(dur - pos, cutOut(), outCurve);
        return juce::jlimit(0.0f, 1.0f, g);
    }
};
