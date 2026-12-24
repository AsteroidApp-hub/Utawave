// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <functional>
#include "PlayheadSmoother.h"
#include "../Project/ProjectManager.h"

class AudioEngine;

/** 再生 / 停止 / 位置の移動 / ループ。録音は RecordingSession が、これを使って行う。
    録音中は位置もループも変えない: 録音の長さ (止めた位置 − 始めた位置) と、ループ録音をテイクに分ける計算は、
    始めた時の範囲のまま再生が進むことを前提にしている。 */
class Transport
{
public:
    Transport(AudioEngine& e, TrackManager& t, const AppSettings& s) : engine(e), tracks(t), settings(s) {}

    struct Loop
    {
        double start { 0.0 }, end { 0.0 };
        bool   active { false };
        bool   hasRange() const { return end > start + 0.001; }
    };

    // ── 知らせる先 ──
    std::function<void()>       onStateChanged;      // 再生 / 停止 / 録音が切り替わった
    std::function<void(double)> onMoved;             // 止まっている時の位置が決まった。すべての画面にそろえて出す
    std::function<void(double)> onHeard;             // 再生中、いま聞こえている位置 (画面の更新ごと)
    std::function<void()>       onLoopSet;           // ループを変えようとした (録音中は、元のままなので表示を戻す)
    std::function<void()>       onLoopEdited;        // ループが変わった
    std::function<void()>       onStopping;          // 停止の始め (録音を先に終える)
    std::function<void(double)> onStarted, onJumped; // 再生を始めた / 位置が飛んだ (遡及録音を合わせる)

    // ── 再生 ──
    void toggle()           { if (playing) stop(); else start(); }
    void start();
    void stop();
    void halt();                       // 録音や位置はそのままで、再生だけを止める
    void rewind();
    void seek(double seconds);         // 位置を動かす時は必ずこれ
    bool isPlaying() const             { return playing; }
    bool isRecording() const           { return recording; }
    bool isRunning() const             { return playing || recording; }
    double getPosition() const         { return position; }   // 画面に出している位置
    // 曲を開いた後に、保存されていた位置とループをエンジンへ渡す
    void loaded();
    void fillIn(ProjectManager::State&);                      // 曲のファイルに残すもの

    // ── ループ (ルーラーの範囲) ──
    const Loop& getLoop() const        { return loop; }
    void setLoop(double start, double end, bool active);
    void setLooping(bool on)           { setLoop(loop.start, loop.end, on && loop.hasRange()); }

    // ── 録音 (RecordingSession から) ──
    void setRecording(bool on)         { recording = on; }
    void startFrom(double playFrom, double returnTo);         // 用意だけ。鳴らすのは roll()
    void roll();
    void resetLoopCount();

    // ── 定期処理 ──
    // 20Hz。ループが折り返したら true
    bool follow();
    // 画面が更新されるたびに。timestamp = 次に画面へ出る時刻、scrub = 押しているキーの向き (止まっている時だけ聞く)
    void frame(double timestamp, const std::function<int()>& scrub);

private:
    void scrubWhileHeld(double timestamp, int direction);
    double heardLater() const;

    AudioEngine&       engine;
    TrackManager&      tracks;
    const AppSettings& settings;

    bool   playing   { false };
    bool   recording { false };
    double position  { 0.0 };
    double startedAt { 0.0 };          // 止めた時に戻る位置
    Loop   loop;
    int    seenWraps { 0 };
    PlayheadSmoother smoother;
    int    scrubbing   { 0 };          // -1 / 0 / 1
    double lastScrubAt { 0.0 };
};
