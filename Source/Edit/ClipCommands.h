// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "ClipEditor.h"

// 選んでいるもの / 範囲に対する編集。どれも 1 回の Undo
namespace ClipCommands
{
    void deleteClips(EditSession&);       // 選んでいる波形
    void deleteMidiClips(EditSession&);   // 選んでいる MIDI クリップ
    void deleteSelected(EditSession&);    // 両方まとめて
    void deleteRange(EditSession&);       // 範囲の部分だけ。範囲選択そのものは残す (テイクの行を移りながら、同じ範囲を続けて消せる)
    void deleteCrossfade(EditSession&);
    void nudge(EditSession&, double seconds);
    void duplicate(EditSession&);
}
