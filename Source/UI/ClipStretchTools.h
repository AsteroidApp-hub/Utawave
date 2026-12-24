// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <map>
#include <optional>
#include "../Edit/ClipEditor.h"

// クリップの伸縮とキー変更。元のファイルの「クリップの範囲 + 前後の余白」だけを、伸縮とキー変更を同時に
// 1 回で作る。伸縮し直す時も 100% へ戻す時も、必ず元のファイルから作る
namespace ClipStretchTools
{
    // ratio は元の長さに対する倍率 (0.5〜2.0)、anchorEnd = true で右端を固定。newKey を省くと今のキーを保つ。
    // 失敗 / キャンセルで false
    bool apply(EditSession&, Track*, AudioClip*, double ratio, bool anchorEnd, std::optional<int> newKey = {});
    void changeKey(EditSession&, const ClipRef&, int semitones);
    // 使っているファイル (再生するファイル / 伸縮の元のファイル) を対応表どおりに差し替え、1 つの Undo に
    // まとめる (レートの変換用)。キーは getFullPathName()。差し替えた数を返す
    int replaceFiles(EditSession&, const std::map<juce::String, juce::File>& fileMap, const juce::String& undoName);
}
