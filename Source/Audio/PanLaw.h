// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once

// パンの計算 (全経路で共通)。リニアバランス則: 中央は左右とも等倍、振った側と反対の ch だけが下がる。
// 再生 / 書き出し / 停止中の試聴 / 入力モニターの返しで式がずれると、同じ設定なのに音量が変わって聞こえる。
struct PanGains
{
    float l { 1.0f };
    float r { 1.0f };
};

// pan: -1 = 左、0 = 中央、+1 = 右
inline PanGains balancePan(float pan, float gain = 1.0f) noexcept
{
    return { gain * ((pan <= 0.0f) ? 1.0f : (1.0f - pan)),
             gain * ((pan >= 0.0f) ? 1.0f : (1.0f + pan)) };
}
