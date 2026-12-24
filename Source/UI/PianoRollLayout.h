// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "../Edit/ControlEvents.h"

/** ピアノロールの画面の位置。時刻と x、音の高さと y、下の欄の値と y の換算と、スクロール・拡大の状態。
    上から ボタンの段 / 小節番号の段 / ノートの面 (左に鍵盤) / 下の欄 (左に見出し) / 横スクロールバー。 */
class PianoRollLayout
{
public:
    static constexpr int kToolbarH   { 26 };
    static constexpr int kRulerH     { 22 };
    static constexpr int kTopH       { kToolbarH + kRulerH };
    static constexpr int kKeyboardW  { 48 };
    static constexpr int kScrollBarH { 12 };

    enum class Zone { Toolbar, Ruler, LaneEdge, Keyboard, LaneHeader, Lane, Corner, Grid };
    Zone zoneAt(juce::Point<int>) const;

    int    width { 0 }, height { 0 };
    double pixelsPerSec { 200.0 };
    int    pitchHeight { 14 };                    // 半音 1 つ分
    int    scrollX { 0 }, scrollY { 0 };

    void setSize(int w, int h) { width = w; height = h; fitLane(); }
    int  viewWidth() const     { return juce::jmax(0, width - kKeyboardW); }

    int    xOf(double secs) const { return kKeyboardW + (int) (secs * pixelsPerSec) - scrollX; }
    double timeAt(int x) const    { return (double) (x - kKeyboardW + scrollX) / juce::jmax(1e-9, pixelsPerSec); }
    double secsOf(int dx) const   { return dx / juce::jmax(1e-9, pixelsPerSec); }
    int    yOf(int pitch) const;                  // 上端。高い音ほど上
    int    pitchAt(int y) const;
    bool   isTimeVisible(double secs, int rightMargin = 0) const;

    // 下の欄。高さは境目のドラッグで変える。窓が低い間は縮め、広げたら利用者が決めた高さに戻す
    int  laneHeight() const { return laneH; }
    void setLaneHeight(int wanted) { wantedLaneH = wanted; fitLane(); }
    int  laneTop() const    { return height - laneH; }
    int  laneBottom() const { return height - kScrollBarH; }
    juce::Rectangle<int> noteArea() const { return { kKeyboardW, kTopH, viewWidth(), juce::jmax(0, laneTop() - kTopH) }; }
    juce::Rectangle<int> laneArea() const { return { kKeyboardW, laneTop() + 1, viewWidth(), juce::jmax(0, laneBottom() - laneTop() - 1) }; }
    float velocityAt(int y) const;
    int   valueAt(int y, ControlKind) const;
    int   yOfValue(int value, ControlKind) const;

    // 拡大縮小。画面上の x にある時刻 / y にある音は動かさない。変わらなければ false
    bool zoomTime(double newPixelsPerSec, double keepTime, int x);
    void zoomPitch(int newPitchHeight, int y);
    int  maxScrollX(double contentSecs) const;
    int  maxScrollY() const;

private:
    static constexpr int kLaneMinH { 40 }, kLaneMaxH { 400 };
    static constexpr int kNotesMinH { 100 };      // ノートの面を最低これだけ残す
    void fitLane();
    int  laneH { 80 }, wantedLaneH { 80 };
};
