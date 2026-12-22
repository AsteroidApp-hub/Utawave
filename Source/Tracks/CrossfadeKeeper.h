// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave
#pragma once
#include <algorithm>
#include <cmath>
#include <map>
#include <vector>
#include "Track.h"
#include "../Audio/ClipCover.h"

// クロスフェードしているクリップの片方を短く切った時の後始末。
// 残りがクロスフェードの 2 倍より短いと、フェードが「クリップの半分まで」に縮められて重なりと
// 長さが合わなくなり、下のクリップが急に切れて聞こえる。そこで重なりの方を縮め、短い
// クロスフェードとしてつなぎ直す。編集の前に find、編集の後に shorten を呼ぶ
namespace CrossfadeKeeper
{
// クリップが音声ファイルのどこを鳴らしているか。切っても変わらないので、残りがどのクリップの
// ものだったかをこれで見分ける
struct Source
{
    juce::File file;
    double     anchor { 0.0 };
    explicit Source(const AudioClip& c) : file(c.getFile()), anchor(c.getFileOffset() - c.getStartPosition()) {}
    bool matches(const AudioClip& c) const { const Source o(c); return o.file == file && std::abs(o.anchor - anchor) < 1.0e-6; }
};
struct Junction { double start, end, fadeOut, fadeIn; Source left, right; };   // クロスフェードの重なり

inline ClipCover::Clip boundsOf(const AudioClip& c)
{
    return { c.getStartPosition(), c.getEndPosition(), c.getFadeInSecs(), c.getFadeOutSecs() };
}

struct Snapshot
{
    std::vector<Junction> junctions;
    std::map<juce::int64, ClipCover::Clip> bounds;   // uid → 編集前の位置とフェード

    // 2 つの重なりと、そこのフェードが編集前のままか
    bool sameOverlap(const AudioClip& left, const AudioClip& right) const
    {
        const auto l = bounds.find(left.getUid()), r = bounds.find(right.getUid());
        return l != bounds.end() && r != bounds.end()
            && l->second.end == left.getEndPosition()     && l->second.fadeOut == left.getFadeOutSecs()
            && r->second.start == right.getStartPosition() && r->second.fadeIn  == right.getFadeInSecs();
    }
};

inline Snapshot find(const Lane& lane)
{
    Snapshot snap;
    for (size_t i = 0; i < lane.clips.size(); ++i)
    {
        snap.bounds[lane.clips[i]->getUid()] = boundsOf(*lane.clips[i]);
        for (size_t j = i + 1; j < lane.clips.size(); ++j)
        {
            const auto *l = lane.clips[i].get(), *r = lane.clips[j].get();
            if (! ClipCover::isCrossfade(boundsOf(*l), boundsOf(*r))) continue;
            if (r->getStartPosition() < l->getStartPosition()) std::swap(l, r);
            snap.junctions.push_back({ r->getStartPosition(), l->getEndPosition(),
                                       l->getFadeOutSecs(), r->getFadeInSecs(), Source(*l), Source(*r) });
        }
    }
    return snap;
}

// willChange(clip) は値を変える直前に呼ばれる (Undo の記録用)。skip(clip) が true のクリップは見ない
template <class WillChange, class Skip>
void shorten(Lane& lane, const Snapshot& before, WillChange&& willChange, Skip&& skip)
{
    constexpr double kEps = 1.0e-6;
    struct Pair { AudioClip* left; AudioClip* right; double shorter; };
    // 縮めた結果、そのクリップの反対側のフェードまで短くなることがあるので、変わらなくなるまで繰り返す
    bool changed = true;
    for (int pass = 0; pass < 4 && changed; ++pass)
    {
        changed = false;
        for (const auto& jn : before.junctions)
        {
            // 重なりの左側 (フェードアウト) と右側 (フェードイン) のどちらの残りか
            std::vector<AudioClip*> lefts, rights;
            for (auto& cp : lane.clips)
            {
                auto* c = cp.get();
                const double s = c->getStartPosition(), e = c->getEndPosition();
                if (e <= jn.start + kEps || s >= jn.end - kEps || skip(c)) continue;
                const bool isLeft  = s < jn.start - kEps || (std::abs(e - jn.end) < kEps && s > jn.start + kEps);
                const bool isRight = ! isLeft && (e > jn.end + kEps || std::abs(s - jn.start) < kEps);
                if (isLeft  && jn.left.matches(*c))  lefts.push_back(c);
                if (isRight && jn.right.matches(*c)) rights.push_back(c);
            }
            std::vector<Pair> pairs;
            for (auto* l : lefts)
                for (auto* r : rights)
                    pairs.push_back({ l, r, std::min(l->getDuration(), r->getDuration()) });
            std::sort(pairs.begin(), pairs.end(), [](const Pair& a, const Pair& b) { return a.shorter < b.shorter; });

            for (const auto& p : pairs)
            {
                const auto l = boundsOf(*p.left), r = boundsOf(*p.right);
                const double overlap = std::min(l.end, r.end) - std::max(l.start, r.start);
                if (overlap <= 0.001) continue;
                if (l.fadeOut >= overlap - 1.0e-4 && r.fadeIn >= overlap - 1.0e-4) continue;   // 重なり全体がフェードのまま
                // つなぎ目もフェードも編集前のまま (離れた所で切った) なら触らない
                if (before.sameOverlap(*p.left, *p.right)
                    || (std::abs(r.start - jn.start) < kEps && std::abs(l.end - jn.end) < kEps
                        && std::abs(l.fadeOut - jn.fadeOut) < kEps && std::abs(r.fadeIn - jn.fadeIn) < kEps)) continue;

                // 短い方はそのまま残し、長い方を縮める
                const bool   keepRight = r.end - r.start <= l.end - l.start;
                const double xf = std::min({ overlap, (l.end - l.start) * 0.5, (r.end - r.start) * 0.5,
                                             keepRight ? r.start - l.start : r.end - l.end });
                if (xf < 0.0005) continue;
                changed = true;
                willChange(p.left);
                willChange(p.right);
                if (keepRight)
                    p.left->setDuration(r.start + xf - l.start);
                else
                {
                    const double shift = l.end - xf - r.start;
                    p.right->setStartPosition(r.start + shift);
                    p.right->setFileOffset(p.right->getFileOffset() + shift);
                    p.right->getGainPointsRW() = AudioClip::trimmedEnvelope(p.right->getGainPoints(), shift);
                    p.right->setDuration(r.end - r.start - shift);
                }
                p.left->setFadeOutSecs(xf);
                p.right->setFadeInSecs(xf);
            }
        }
    }
}
}
