// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <iterator>
#include <set>

/** トラックヘッダの選択まわりの純関数 (JUCE 非依存)。 */
namespace TrackSelection
{
// クリック後の「主選択」(Shift+M / Shift+R や貼り付け先が対象にするトラック)。
// Cmd+クリックで選択から外したトラックを主選択に残すと、見た目は選ばれていないトラックに
// ショートカットが効いてしまうため、残っている選択のうち一番近いものへ移す (無ければ -1)
inline int primaryAfterClick (const std::set<int>& selected, int clicked)
{
    if (selected.count (clicked) > 0) return clicked;
    if (selected.empty()) return -1;
    auto next = selected.lower_bound (clicked);
    if (next == selected.end())   return *std::prev (next);
    if (next == selected.begin()) return *next;
    const int after = *next, before = *std::prev (next);
    return (after - clicked) < (clicked - before) ? after : before;
}
}
