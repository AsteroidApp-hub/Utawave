// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "ClipGrips.h"
#include "TimelineScene.h"
#include <algorithm>

namespace
{
constexpr int kHandleHitPx    { 6 };    // フェードの三角 / 音量の点の半径
constexpr int kXfadeHandleHitPx { 8 };  // クロスフェードの両端
constexpr int kStretchHitPx   { 12 };   // 下側の角 (伸縮) の高さ

struct Box   // クリップの画面上の四角
{
    int left, width, top, bottom;
    Box(const TimelineScene& s, const ClipRef& ref)
    {
        const auto row = s.layout.laneSpan(ref.trackIdx, ref.laneIdx);
        left   = s.layout.left(*ref.clip);
        width  = s.layout.width(*ref.clip);
        top    = row.top + 1;
        bottom = row.bottom() - 2;
    }
    int right() const  { return left + width; }
    int height() const { return bottom - top; }
};

ClipGrip fadeAt(const TimelineScene& s, const ClipRef& ref, const Box& box, int x, int y)
{
    const auto& clip = *ref.clip;
    if (y >= box.top && y < box.top + 12)   // 上の 12px: フェードの三角
    {
        if (std::abs(x - (box.left + (int) s.layout.widthOf(clip.getFadeInSecs()))) <= kHandleHitPx)     return ClipGrip::FadeIn;
        if (std::abs(x - (box.right() - (int) s.layout.widthOf(clip.getFadeOutSecs()))) <= kHandleHitPx) return ClipGrip::FadeOut;
    }

    // 自動クロスフェードが ON の時は、別の音声とくっついている端のフェードを、どの高さでも掴める
    if (! s.settings.autoCrossfade || ref.lane == nullptr) return ClipGrip::None;
    const auto joined = [&](double (AudioClip::*edge)() const, double at)
    {
        return std::any_of(ref.lane->clips.begin(), ref.lane->clips.end(), [&](const auto& other)
        {
            return other.get() != &clip && std::abs((other.get()->*edge)() - at) <= 0.002
                && ! AudioClip::isSameContinuousAudio(*other, clip);
        });
    };
    const auto isAt = [&](double secs) { return std::abs(x - (int) s.layout.xOf(secs)) <= kHandleHitPx; };
    const double start = clip.getStartPosition(), end = clip.getEndPosition();
    if (isAt(start + clip.getFadeInSecs()) && joined(&AudioClip::getEndPosition, start))   return ClipGrip::FadeIn;
    if (isAt(end - clip.getFadeOutSecs())  && joined(&AudioClip::getStartPosition, end))   return ClipGrip::FadeOut;
    return ClipGrip::None;
}

ClipGrip edgeAt(const TimelineScene& s, const ClipRef& ref, const Box& box, int x, int y)
{
    // 下の角 = 伸縮。ARA を使っているクリップではファイルを差し替えられないので出さない (キー変更と同じ)
    if (s.timeStretch && ! ref.clip->getAra().isActive() && box.width >= 24 && box.height() >= 24
        && y >= box.bottom - kStretchHitPx && y <= box.bottom + 1)
    {
        if (x <= box.left + 10)    return ClipGrip::StretchLeft;
        if (x >= box.right() - 10) return ClipGrip::StretchRight;
    }
    if (box.width >= 20)
    {
        if (x <= box.left + 8)    return ClipGrip::ResizeLeft;
        if (x >= box.right() - 8) return ClipGrip::ResizeRight;
    }
    return ClipGrip::None;
}

ClipGrip gainAt(const TimelineScene& s, const ClipRef& ref, const Box& box, int x, int y)
{
    // 左下の dB の表示
    if (box.width >= 70 && box.height() >= 30 && juce::Rectangle<int>(box.left + 4, box.bottom - 13, 56, 12).contains(x, y))
        return ClipGrip::Gain;
    if (! s.settings.showClipGain) return ClipGrip::None;
    if (ClipGrips::gainPointAt(s, ref, x, y) >= 0) return ClipGrip::GainPoint;
    // 上下と左右の端を除いた所。押すと点を足す
    const bool inside = y >= box.top + 14 && y <= box.bottom - 14 && x > box.left + 8 && x < box.right() - 8;
    return inside ? ClipGrip::GainPoint : ClipGrip::None;
}

ClipGrip toolAt(const TimelineScene& s, const Box& box, int y)
{
    if (s.settings.toolMode == ToolMode::Selection) return ClipGrip::Range;
    // 両方のツール: 上半分 = 範囲選択、下半分 = 動かす (低い行では動かすだけ)
    const bool upperHalf = box.height() >= 30 && y < (box.top + box.bottom) / 2;
    return s.settings.toolMode == ToolMode::Both && upperHalf ? ClipGrip::Range : ClipGrip::Move;
}
}

float ClipGrips::gainLineNorm(float dB)
{
    return dB >= 0.0f ? juce::jlimit(0.0f, 1.0f, dB / 12.0f) : juce::jlimit(-1.0f, 0.0f, dB / 60.0f);
}

int ClipGrips::gainPointAt(const TimelineScene& s, const ClipRef& ref, int x, int y)
{
    const Box   box(s, ref);
    const int   middle = (box.top + box.bottom) / 2, half = box.height() / 2;
    const float base   = juce::Decibels::gainToDecibels(ref.clip->getGain(), -60.0f);
    const auto& points = ref.clip->getGainPoints();
    for (size_t i = 0; i < points.size(); ++i)
        if (std::abs(x - (box.left + (int) s.layout.widthOf(points[i].time))) <= kHandleHitPx
            && std::abs(y - (middle - (int) (gainLineNorm(base + points[i].dB) * half))) <= kHandleHitPx)
            return (int) i;
    return -1;
}

ClipGrip ClipGrips::at(const TimelineScene& s, const ClipRef& ref, int x, int y)
{
    if (! ref.valid()) return ClipGrip::None;
    const Box box(s, ref);
    for (const auto part : { fadeAt, edgeAt, gainAt })
        if (const auto grip = part(s, ref, box, x, y); grip != ClipGrip::None) return grip;
    return toolAt(s, box, y);
}

bool ClipGrips::isCrossfade(const TimelineScene& s, const AudioClip& left, const AudioClip& right)
{
    // 片方がもう片方の中に収まる重なりはクロスフェードの境目ではない (掴むと長いクリップの
    // 真ん中が「クロスフェードの中央」になり、両方がゆがむ)
    if (right.getStartPosition() <= left.getStartPosition() || right.getEndPosition() <= left.getEndPosition()) return false;
    return s.settings.autoCrossfade || left.getFadeOutSecs() >= kCrossfadeFadeMinSecs || right.getFadeInSecs() >= kCrossfadeFadeMinSecs;
}

// 右端 = 左のクリップの終わり / 左端 = 右のクリップの始まり / 間 = 重なりごと動かす
ClipGrips::CrossfadeHit ClipGrips::crossfadeAt(const TimelineScene& s, const ClipRef& ref, int x)
{
    if (ref.lane == nullptr) return {};
    for (auto& other : ref.lane->clips)
    {
        if (other.get() == ref.clip) continue;
        CrossfadeHit hit { ref.clip, other.get() };
        if (hit.right->getStartPosition() < hit.left->getStartPosition()) std::swap(hit.left, hit.right);
        const double from = hit.right->getStartPosition(), to = hit.left->getEndPosition();
        if (juce::jmin(to, hit.right->getEndPosition()) - from <= ClipEditor::kOverlapEpsilonSecs || ! isCrossfade(s, *hit.left, *hit.right)) continue;

        const int l = (int) s.layout.xOf(from), r = (int) s.layout.xOf(to);
        if      (std::abs(x - r) <= kXfadeHandleHitPx) hit.grip = ClipGrip::CrossfadeRight;
        else if (std::abs(x - l) <= kXfadeHandleHitPx) hit.grip = ClipGrip::CrossfadeLeft;
        else if (x > l && x < r)                       hit.grip = ClipGrip::CrossfadeCentre;
        if (hit.grip != ClipGrip::None) return hit;
    }
    return {};
}
