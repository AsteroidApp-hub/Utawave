// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "ClipEditor.h"

// テイクの採用 (テイクの行から、選んだ範囲を一番上の行へ移す) と、テイクだけを聞く操作
namespace TakeCommands
{
    // テイクの行の [from, to] を採用する。Shift+↑ / ↑ ボタン / スワイプで共通。採用したら true
    bool promote(EditSession&, Track* track, Lane* take, double from, double to);
    // 範囲選択がテイクの行にあればその範囲、無ければ選んでいるテイクのクリップ全体 (Shift+↑)
    bool promoteFocused(EditSession&);
    // 決まった行の ↑ ボタン。範囲選択があればその範囲、無ければ選んでいるクリップ全体
    bool promoteLane(EditSession&, int trackIdx, int laneIdx);
    bool canPromoteLane(const EditSession&, int trackIdx, int laneIdx);
    // 聞き比べる行を 1 つ上 / 下へ (Option+↑↓)。範囲選択が無ければ、選んでいるクリップの長さの範囲にしてから動かす
    bool moveFocus(EditSession&, int delta);
    // テイクだけを聞く / やめる。範囲選択がテイクの行にあればその行、無ければ選んでいるクリップのテイク
    bool toggleSolo(EditSession&);
}
