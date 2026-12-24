// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "ClipEditor.h"

// タイムライン上の MIDI クリップの編集。どれも 1 回の Undo
namespace MidiClipCommands
{
    using Snap = std::function<double(double)>;                               // 曲の中の時刻をグリッドへ寄せる
    using Bars = std::function<std::pair<double, double>(double, double)>;    // [始まり, 終わり] を含む小節の範囲

    void split(EditSession&, Track&, MidiClip&, double at);
    // 選んでいる MIDI クリップのうち、track の上のものを 1 つにまとめる (録音で分かれたものをつなぐ用途)
    void merge(EditSession&, Track&);
    // 全部のノートの始まりをグリッドへ寄せる (長さはそのまま)。クリップは作り直さないので、開いているピアノロールはそのまま追従する
    void quantize(EditSession&, MidiClip&, const Snap&);
    // 録音した MIDI を小節単位のクリップにして置く。重なる部分は置き換える (テイクは作らない)。置いたら true
    bool placeRecorded(EditSession&, Track&, const std::vector<juce::MidiMessage>& events, double stopPos,
                       const Bars& barsAround, ClipEditor::Step step);
}
