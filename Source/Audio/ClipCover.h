// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave
#pragma once

#include <algorithm>
#include <vector>

// 同じレーンで重なったクリップのうち、実際に鳴らす区間を求める純粋な計算 (JUCE 非依存)。
// レーンの並びは「後ろが前面」。前面のクリップに覆われた部分は鳴らさない。ただし両方のクリップが
// 重なり全体でフェードしている場合 (= クロスフェード) は切らずに両方を鳴らす。
namespace ClipCover
{
    struct Clip
    {
        double start { 0.0 }, end { 0.0 };
        double fadeIn { 0.0 }, fadeOut { 0.0 };
    };

    struct Segment
    {
        double start { 0.0 }, end { 0.0 };
        bool   cutLeft  { false };   // 左端が元のクリップの端でなく、前面のクリップに切られた端か
        bool   cutRight { false };
    };

    inline bool isCrossfade(const Clip& back, const Clip& front)
    {
        constexpr double kTol = 0.005;
        if (front.start > back.start && front.end >= back.end)        // back の右端に front が重なる
        {
            const double ovr = back.end - front.start;
            return ovr > 0.001 && back.fadeOut >= ovr - kTol && front.fadeIn >= ovr - kTol;
        }
        if (front.start <= back.start && front.end < back.end)        // back の左端に front が重なる
        {
            const double ovr = front.end - back.start;
            return ovr > 0.001 && back.fadeIn >= ovr - kTol && front.fadeOut >= ovr - kTol;
        }
        return false;
    }

    // clips[index] の鳴らす区間 (開始順)。全部覆われていれば空
    // 隣り合うクリップの境目は、保存や計算の端数でごくわずかに重なる。1 サンプル未満の重なりでは切らない
    constexpr double kTouch = 2.0e-5;

    inline std::vector<Segment> visibleSegments(const std::vector<Clip>& clips, size_t index)
    {
        const Clip& c = clips[index];
        std::vector<Segment> segs { { c.start, c.end, false, false } };
        for (size_t j = index + 1; j < clips.size() && ! segs.empty(); ++j)
        {
            const Clip& f = clips[j];
            if (f.end <= f.start || f.end <= c.start + kTouch || f.start >= c.end - kTouch || isCrossfade(c, f)) continue;
            std::vector<Segment> next;
            for (const auto& s : segs)
            {
                if (f.end <= s.start + kTouch || f.start >= s.end - kTouch) { next.push_back(s); continue; }
                if (f.start > s.start + kTouch) next.push_back({ s.start, f.start, s.cutLeft, true });
                if (f.end   < s.end - kTouch)   next.push_back({ f.end, s.end, true, s.cutRight });
            }
            segs.swap(next);
        }
        return segs;
    }
}
