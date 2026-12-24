// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <optional>
#include "../Edit/ClipSelection.h"
#include "../Edit/RangeSelection.h"

/** タイムラインの画面上の位置の計算 (時刻 ↔ 横、行 ↔ 縦、そこに何があるか)。描画と掴む判定で同じ値を使う。 */
class TimelineLayout
{
public:
    explicit TimelineLayout(TrackManager& tm) : tracks(tm) {}

    double bpm           { 120.0 };
    double pixelsPerBeat { 80.0 };
    double scrollX       { 0.0 };
    int    scrollY       { 0 };
    std::function<juce::Rectangle<int>()> area;   // 行を並べる所 (ルーラーとスクロールバーを除く)

    // ── 横 ──
    double widthOf(double secs) const { return secs * (bpm / 60.0) * pixelsPerBeat; }
    double xOf(double secs) const     { return secs * (bpm / 60.0) * pixelsPerBeat - scrollX; }
    double timeAt(double x) const     { return (x + scrollX) / ((bpm / 60.0) * pixelsPerBeat); }
    // クリップの左端と幅 (波形 / MIDI 共通)
    template <typename Clip> int left(const Clip& c) const  { return (int) xOf(c.getStartPosition()); }
    template <typename Clip> int width(const Clip& c) const { return juce::jmax(4, (int) widthOf(c.getDuration())); }

    // ── 縦 ──
    // 見えない行 (閉じたフォルダの中) は高さ 0 = どの y も含まない
    struct Span
    {
        int  top { 0 }, height { 0 };
        int  bottom() const        { return top + height; }
        bool contains(int y) const { return y >= top && y < bottom(); }
    };
    using Row = RangeSelection::Row;
    Span trackSpan(int trackIdx) const;                    // トラック全体 (テイクの行も含む)
    Span laneSpan(int trackIdx, int laneIdx) const;        // 1 行
    std::optional<Row> rowAt(int y) const;                 // どの行の上でもなければ無し
    std::optional<Row> nearestRow(int y) const;            // 外なら端の行 (縦のドラッグ用)。トラックが 1 本も無ければ無し

    // ── そこに何があるか ──
    ClipRef clipAt(int x, int y) const;                    // 重なっていれば手前のもの
    struct MidiHit
    {
        MidiClip* clip { nullptr };
        Track*    track { nullptr };
        enum class Part { body, title, leftEdge, rightEdge } part { Part::body };
        bool onEdge() const { return part == Part::leftEdge || part == Part::rightEdge; }
    };
    MidiHit midiAt(int x, int y) const;
    Track*  midiTrackAt(int y) const;                      // クリップの有無に関わらず、その高さの MIDI トラック

private:
    TrackManager& tracks;
};
