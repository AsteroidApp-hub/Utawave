// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <vector>
#include "ClipSelection.h"

/** 時間の範囲選択と、それが対象にする行 (トラックとレーン)。 */
class RangeSelection
{
public:
    explicit RangeSelection(TrackManager& tm) : tracks(tm) {}

    struct Row
    {
        int track { -1 }, lane { -1 };
        bool operator==(const Row& o) const { return track == o.track && lane == o.lane; }
        bool operator<(const Row& o) const  { return track != o.track ? track < o.track : lane < o.lane; }
    };

    // ── 時間 ──
    double start { 0.0 }, end { 0.0 };
    bool   active { false };
    bool   exists() const { return end > start + 0.001; }

    // ── 行 ──
    // どのトラックの上でもない所から選んだ時 (row().track < 0) は、全部が対象
    const Row& row() const { return anchor; }
    void setRow(Row r) { anchor = r; far = {}; }           // 1 行だけ
    void extendTo(Row r) { far = r == Row { anchor.track, juce::jmax(0, anchor.lane) } ? Row {} : r; }
    bool moveRow(int delta);                                // 聞き比べ用に上下へ 1 行ずつ。動けたら true
    bool trackSpan(int& first, int& last) const;            // 行を選んでいなければ false
    std::vector<Row> rows() const;                          // 見えている行だけ・上から順
    bool coversTrack(int trackIdx) const;

    // 実際に編集する対象 (画面の色が付いている所と同じ)
    std::vector<std::pair<Track*, Lane*>> lanes() const;
    std::vector<Track*> targetTracks() const;
    std::vector<MidiClipRef> midiInside() const;            // 範囲と重なる MIDI クリップ

private:
    TrackManager& tracks;
    Row anchor;   // 押し始めた行
    Row far;      // 複数の行を選んでいる時の、反対の端 (1 行なら track = -1)
};
