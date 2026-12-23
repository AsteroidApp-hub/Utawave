// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>

// プラグインの処理を呼ぶ時の守り。C++ 例外を投げるプラグインがあり、受け止めないとアプリごと終了して
// 保存していない作業が消える。どのスレッドから使ってもよい (例外が無ければ余分な処理は無い)
namespace PluginGuard
{
    // f を実行する。例外を投げたら false
    template <typename Fn>
    bool call(Fn&& f) noexcept
    {
        try { f(); return true; }
        catch (...) { return false; }
    }

    // 止まったプラグイン・直ったプラグインが出るたびに増える。画面側はこれが変わった時だけ調べる
    inline std::atomic<int> changes { 0 };

    // プラグインの出力の上限 (絶対値・+18dBFS 相当)。画面でモードを切り替えた時などに、作り直しの途中の
    // でたらめな値を吐くプラグインがある。そのまま流すと爆音になり、後ろのリバーブなどの中身も壊れる。
    // 普通の音がここまで大きくなることは無く、でたらめな値は桁違い (1e10 等) なので、間違えて切ることは無い
    constexpr float kMaxSample = 8.0f;

    // 上限を超える値を抑え、数でない値 (NaN / Inf) は 0 にする。問題が無ければ書き換えない
    inline void repair(float* d, int n) noexcept
    {
        bool bad = false;
        for (int i = 0; i < n; ++i) bad |= ! (std::abs(d[i]) <= kMaxSample);   // NaN は、どんな比較も false になる
        if (! bad) return;
        for (int i = 0; i < n; ++i)
            d[i] = std::isfinite(d[i]) ? std::clamp(d[i], -kMaxSample, kMaxSample) : 0.0f;
    }
}
