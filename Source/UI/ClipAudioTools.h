// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "../Edit/ClipEditor.h"

// 音声の中身を読む編集 (右クリックメニュー)。案内や進み具合の窓を出すものもある
namespace ClipAudioTools
{
    // 同じ行で選んでいるクリップを 1 つの音声ファイルにまとめる。folder は曲の Audio フォルダ (空なら元のファイルの隣)
    void consolidate(EditSession&, juce::File folder);

    struct Silence { double thresholdDb, minSecs, padBefore, padAfter, fade; };
    void askStripSilence(EditSession&, const ClipRef&);
    void stripSilence(EditSession&, const ClipRef&, const Silence&);

    void detectTempo(EditSession&, const ClipRef&, std::function<void(double bpm)> useIt);
    void matchLoudness(EditSession&, const ClipRef&, double targetLufs);   // クリップゲインを変える
}
