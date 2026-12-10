#pragma once

#include "Track.h"
#include <algorithm>
#include <vector>

// テイクレーンのクリップのうち「Lane 0 に採用されている区間」を求める (表示専用・純関数)。
// 採用 (↑ / スワイプ / ループ録音の最終テイク配置 / 通常録音) は Lane 0 に
// 同じファイル・同じ位置対応のコピーを置くので、isSameContinuousAudio で一致を判定できる。
namespace TakeUsage
{
    struct Range { double start, end; };

    inline std::vector<Range> usedRanges(const AudioClip& take, const Lane& lane0)
    {
        std::vector<Range> out;
        const double tStart = take.getStartPosition();
        const double tEnd   = tStart + take.getDuration();
        for (const auto& c : lane0.clips)
        {
            if (c == nullptr || !AudioClip::isSameContinuousAudio(take, *c)) continue;
            const double s = std::max(tStart, c->getStartPosition());
            const double e = std::min(tEnd, c->getStartPosition() + c->getDuration());
            if (e - s > 1.0e-6) out.push_back({ s, e });
        }
        std::sort(out.begin(), out.end(),
                  [](const Range& a, const Range& b) { return a.start < b.start; });

        std::vector<Range> merged;
        for (const auto& r : out)
        {
            if (!merged.empty() && r.start <= merged.back().end + 1.0e-6)
                merged.back().end = std::max(merged.back().end, r.end);
            else
                merged.push_back(r);
        }
        return merged;
    }

    inline bool laneHasUsedTake(const Track& track, int laneIdx)
    {
        if (laneIdx <= 0 || laneIdx >= track.getLaneCount()) return false;
        const Lane* lane0 = track.getLane(0);
        const Lane* lane  = track.getLane(laneIdx);
        if (lane0 == nullptr || lane == nullptr) return false;
        for (const auto& c : lane->clips)
            if (c != nullptr && !usedRanges(*c, *lane0).empty())
                return true;
        return false;
    }
}
