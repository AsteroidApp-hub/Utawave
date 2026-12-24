// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <map>
#include "../AppSettings.h"
#include "../Edit/ClipEditor.h"
#include "ClipGrips.h"
#include "TimelineLayout.h"

/** タイムラインの画面の状態。TimelineView が 1 つ持ち、マウス操作 (TimelineGesture) と描画 (TimelinePainter) が共有する。 */
struct TimelineScene
{
    explicit TimelineScene(TrackManager& tm) : tracks(tm), session(tm), layout(tm) {}

    TrackManager&  tracks;
    EditSession    session;
    TimelineLayout layout;
    AppSettings    settings;                     // 曲の設定の写し

    double playheadSecs { 0.0 };
    double sampleRate   { 44100.0 };
    double waveformZoom { 1.0 };                 // 波形の振幅の倍率

    // 環境設定
    bool swipeComping      { false };            // テイクの行のドラッグで、その範囲を採用する
    bool highlightUsedTakes { true };            // 採用中の区間を強調する (表示だけ)
    bool timeStretch       { false };            // 下側の角のドラッグで伸縮する

    // マウスが載っているクリップと、掴める角 (強調表示する)
    AudioClip* hoveredClip { nullptr };
    ClipGrip   hoveredGrip { ClipGrip::None };
    ClipGrip   heldGrip    { ClipGrip::None };   // 今、動かしている所

    std::map<juce::String, float> araAnalysing;  // ARA プラグインが解析中のファイル (絶対パス → 進み具合 0..1・不明は -1)
    std::optional<double> midiRecordingFrom;     // MIDI 録音中なら、録音を始めた位置

    // ── 時刻のそろえ方 (描くグリッドと同じ歩き方。途中の拍子 / テンポの変更にも合う) ──
    double snap(double secs) const { return snap(secs, settings.bpmChanges); }
    double snap(double secs, const std::vector<BpmChange>& changes) const;
    double snapUnlessFree(double secs, const juce::MouseEvent& e) const   // Cmd / Ctrl を押している間は、吸着を一時解除する
    { return e.mods.isCommandDown() ? secs : snap(secs); }
    double gridUnitSecs() const;                 // グリッドの 1 つ分 (Off なら 1 拍)
    bool   hasGrid() const { return snapModeUnitSecs(settings.snapMode, layout.bpm) > 0.0; }

    std::function<int(int bar1)> beatsInBar;     // その小節の拍の数 (小節番号は 1 から)

    // ── 外へ頼むこと ──
    std::function<void()>               repaint;
    std::function<void(double)>         seek;
    std::function<void(double, double)> selectRange;
    std::function<void(const ClipState&, bool stereo, Lane* from, AudioClip*)> moveToNewTrack;
    std::function<void()>               tracksChanged;   // 行の数や高さが変わった
};
