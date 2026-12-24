// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "ClipEditor.h"

/** コピーした波形と MIDI のクリップ。両方を一緒に扱う。 */
class ClipClipboard
{
public:
    void copy(EditSession&);                // 範囲選択があれば範囲の部分だけ、無ければ選んでいるクリップ
    void cut(EditSession&);
    void paste(EditSession&, double at, Track* preferred = nullptr) const;
    void clear();                           // 別の曲へ切り替える時 (前の曲のトラックと音声を指すため)
    juce::Array<juce::File> files() const;  // コピー中のクリップが使う音声ファイル (伸縮の元のファイルも)

private:
    // コピー元のトラックは消えていることがあるので、比べるだけにする (今もあると確かめるまで中を見ない)
    struct Wave
    {
        ClipState clip;
        Track*    from { nullptr };
        int       laneIdx { 0 };            // 行は番号で持ち、貼る時に今のトラックから引き直す
    };
    struct Midi
    {
        ClipEditor::NewMidiClip clip;       // startPos は曲の先頭から
        Track* from { nullptr };
    };
    std::vector<Wave> waves;
    std::vector<Midi> midi;
    double rangeStart { -1.0 };             // 範囲をコピーした時の、範囲の始まり (負 = クリップを丸ごとコピー)

    void copyWholeClips(const EditSession&);
    void copyRange(const EditSession&);
    void copyRangeOfLane(const RangeSelection&, Track& track, int laneIdx);
    void copyRangeOfMidi(const RangeSelection&, Track& track);
    double origin() const;
    bool   isFromManyRows(const TrackManager&) const;
    void   pasteMidi(EditSession&, Track* preferred, double shift) const;
};
