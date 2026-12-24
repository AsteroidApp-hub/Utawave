// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <functional>
#include "MusicState.h"
#include "../Project/ProjectManager.h"

/** 曲のテンポ・拍子・マーカーの変更 (すべて Undo できる)。
    録音中はテンポと拍子を変えない (録っている長さと小節がずれるため)。マーカーはルーラーが持っている。 */
class MusicEditor
{
public:
    enum class Step { New, Same };      // 新しい 1 回にする / 今のまとまりに足す

    MusicEditor(AppSettings& s, juce::UndoManager& u) : settings(s), undo(u) {}

    std::function<std::vector<Marker>()>     getMarkers;
    std::function<void(const MusicState&)>   onChanged;     // 元に戻す / やり直しでも
    std::function<bool()>                    isRecording;
    std::function<void()>                    onRefused;     // 録音中に変えようとした

    double getBpm() const { return bpm; }                   // 曲の頭のテンポ
    void   setBpm(double newBpm);
    void   setBpmAt(double seconds, double newBpm);         // その位置から先
    void   setMeterAt(int bar, int numerator, int denominator);   // bar は 1 から
    void   clearMarkers();
    bool   refuseWhileRecording();                          // 録音中なら知らせて true

    // ── ほかの所で変えたものを積む ──
    MusicState now() const { return MusicState::of(settings, getMarkers()); }
    void record(const MusicState& before)                                    { record(before, now()); }
    void record(const MusicState& before, const MusicState& after, Step step = Step::New);   // 同じなら積まない

    void fillIn(ProjectManager::State& state) { state.bpm = &bpm; }

private:
    void edit(const std::function<void(MusicState&)>& change);
    void apply(const MusicState&);

    AppSettings&       settings;
    juce::UndoManager& undo;
    double             bpm { 120.0 };
};
