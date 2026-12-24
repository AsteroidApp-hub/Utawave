// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <algorithm>
#include <cmath>
#include <utility>

// 再生バーを滑らかに動かす計算 (JUCE 非依存)。
// エンジンの位置は音の 1 ブロックごとに飛び飛びに進むので、そのまま描くと拡大した時にカクつく。
// 画面が更新される時刻に合わせて等速で進め、エンジンの位置へ少しずつ寄せる。
class PlayheadSmoother
{
public:
    struct Loop
    {
        bool   active { false };
        double start { 0.0 }, end { 0.0 };
        bool   usable() const { return active && end > start + 0.001; }
    };

    void reset() { running = false; }

    // now = 次に画面へ出る時刻 (秒・増えるだけ) / enginePos = エンジンの位置 /
    // heardLater = 鳴らしてから耳に届くまでの遅れ。戻り値は「いま聞こえている位置」
    double advance(double now, double enginePos, double heardLater, const Loop& loop)
    {
        if (!std::exchange(running, true))
        {
            position  = enginePos;
            wrappedAt = -1.0e9;
        }
        else
        {
            // ループの終わりの近くから頭の近くへ戻った時だけを折り返しとみなす (手前へのシークと区別する)
            if (loop.usable() && enginePos < lastEnginePos - 0.05 && lastEnginePos > loop.end - 0.5 && enginePos < loop.start + 0.5)
                wrappedAt = now;

            position += std::clamp(now - lastNow, 0.0, 0.1);   // 画面の更新がしばらく止まった後に飛ばないように
            const double behind = enginePos - position;
            // エンジンの位置が本当に飛んだ時だけ、すぐ合わせる。音の処理が一瞬遅れただけの時は、
            // バーが先へ行っていても戻さずに待つ (数秒に 1 回バーが戻って見えるのを防ぐ)
            const bool jumpedBack = enginePos < lastEnginePos - 0.001;
            if (behind > 0.10 || (behind < -0.10 && jumpedBack)) position  = enginePos;
            else                                                 position += behind * (behind < 0.0 ? 0.04 : 0.12);
        }
        lastEnginePos = enginePos;
        lastNow       = now;
        return heardPosition(now, heardLater, loop);
    }

private:
    double heardPosition(double now, double heardLater, const Loop& loop) const
    {
        const double heard = std::max(0.0, position - heardLater);
        // 折り返した直後は、まだループの終わりが聞こえている。位置だけで決めると、ループの手前から
        // 普通に入ってきた時も終わりに表示してしまうので、折り返した時刻も見る
        if (!loop.usable() || position < loop.start || heard >= loop.start || now - wrappedAt > heardLater + 0.25) return heard;
        const double length = loop.end - loop.start;
        double into = std::fmod(position - heardLater - loop.start, length);   // ループより長い遅れでも範囲の中に収める
        if (into < 0.0) into += length;
        return loop.start + into;
    }

    bool   running { false };
    double position { 0.0 }, lastNow { 0.0 }, lastEnginePos { 0.0 }, wrappedAt { -1.0e9 };
};
