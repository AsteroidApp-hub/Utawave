// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "../AppSettings.h"
#include "../Tracks/MidiClip.h"
#include "../UI/GridSnapMath.h"

/** MIDI クリップの中の時刻 (先頭からの秒) と、曲の小節・拍・グリッドの換算。
    線はタイムラインの小節線と同じ (クリップの位置と、途中のテンポ・拍子の変化を含む)。 */
class MidiGrid
{
public:
    MidiGrid(const MidiClip& c, double bpm) : clip(c) { timing.initialBpm = bpm; }

    SnapMode mode { SnapMode::Sixteenth };
    bool on() const { return mode != SnapMode::Off; }
    bool setTiming(const AppSettings& project);             // テンポと拍子だけを写す。変わったら true

    double snap(double secs) const;                         // 最寄りの線 (Off ならそのまま)
    double nextLine(double secs) const;                     // secs より後の最初の線
    double nextBarLine(double secs) const;                  // secs か、その後の最初の小節線
    double beatsBetween(double a, double b) const;
    double advance(double secs, double beats) const;        // 拍で進める / 戻す
    double beatsOf(SnapMode length, double secs) const;     // 音の長さの拍数 (1/1 は、secs のある小節の長さ)
    double cellEnd(double secs) const { return advance(secs, beatsOf(mode, secs)); }   // グリッド 1 つ分先

    // from から順に線を渡す。fine = グリッドの細い線も。fn(時刻, 種類, グリッドの線か, 小節番号) が false で終わり
    template <typename Fn> void forEachLine(double from, bool fine, Fn&& fn) const
    {
        const double at = clip.getStartPosition();
        GridSnapMath::forEachLine(at + from, fine ? mode : SnapMode::Off, timing,
                                  [&](double t, GridSnapMath::Line kind, bool onGrid, int bar) { return fn(t - at, kind, onGrid, bar); });
    }

private:
    const MidiClip& clip;
    AppSettings     timing;
};
