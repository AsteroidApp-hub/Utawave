// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// X キー (クロスフェード) と F キー (フェード)。どのクリップの間 / 端に掛けるかを集めてから、まとめて掛ける

#include "../Audio/ZeroCrossing.h"
#include "TimelineView.h"
#include <algorithm>

namespace
{
// 1 か所分。両方ある = 2 つの間のクロスフェード、left だけ = フェードアウト、right だけ = フェードイン
struct FadeJob
{
    AudioClip* left;
    AudioClip* right;
};

// 右が左の中に収まっている所は境目ではない (左のフェードアウトが、右の無い位置に来てしまう)
bool endsInside(const AudioClip& right, const AudioClip& left)
{
    return right.getEndPosition() <= left.getEndPosition() + 0.001;
}

// X キー・範囲あり: 範囲の中で触れ合っている隣同士。範囲全体を 1 つの長いクロスフェードにはしない
// (範囲の中の関係ないクリップまで巻き込むため)
void findJointsInRange(const Lane& lane, double from, double to, std::vector<FadeJob>& jobs)
{
    constexpr double kTouch = 0.005;
    std::vector<AudioClip*> sorted;
    for (auto& c : lane.clips) sorted.push_back(c.get());
    std::sort(sorted.begin(), sorted.end(),
              [](AudioClip* a, AudioClip* b) { return a->getStartPosition() < b->getStartPosition(); });
    for (size_t i = 0; i + 1 < sorted.size(); ++i)
    {
        auto *left = sorted[i], *right = sorted[i + 1];
        const double end = left->getEndPosition(), start = right->getStartPosition();
        if (end + kTouch < start || endsInside(*right, *left)) continue;
        if (juce::jmax(from, juce::jmin(end, start)) > juce::jmin(to, juce::jmax(end, start)) + kTouch) continue;   // 範囲の外
        jobs.push_back({ left, right });
    }
}

// X キー・範囲なし: 選んだクリップと、それに重なっている同じ行のクリップ
void findOverlapsWith(AudioClip& clip, const Lane& lane, std::vector<FadeJob>& jobs)
{
    for (auto& other : lane.clips)
    {
        if (other.get() == &clip) continue;
        const bool   clipFirst = clip.getStartPosition() < other->getStartPosition();
        auto* const  left  = clipFirst ? &clip : other.get();
        auto* const  right = clipFirst ? other.get() : &clip;
        const double overlap = juce::jmin(left->getEndPosition(), right->getEndPosition()) - right->getStartPosition();
        if (overlap < 0.001 || endsInside(*right, *left)) continue;
        if (std::any_of(jobs.begin(), jobs.end(), [&](const FadeJob& j) { return (j.left == left && j.right == right)
                                                                               || (j.left == right && j.right == left); })) continue;
        jobs.push_back({ left, right });
    }
}

// F キー: 範囲の中に終わりがあるクリップ (一番後ろ) と、始まりがあるクリップ (一番前)
void findEndsInRange(const Lane& lane, double from, double to, std::vector<FadeJob>& jobs)
{
    auto inRange = [=](double t) { return t >= from - 0.005 && t <= to + 0.005; };
    AudioClip *ending = nullptr, *starting = nullptr;
    for (auto& c : lane.clips)
    {
        if (inRange(c->getEndPosition())   && (ending == nullptr   || c->getEndPosition()   > ending->getEndPosition()))     ending = c.get();
        if (inRange(c->getStartPosition()) && (starting == nullptr || c->getStartPosition() < starting->getStartPosition())) starting = c.get();
    }
    if (ending == starting) return;   // 1 つのクリップが丸ごと範囲の中 (または何も無い)
    if (ending   != nullptr) jobs.push_back({ ending, nullptr });
    if (starting != nullptr) jobs.push_back({ nullptr, starting });
}

// 右は動かさず、左を右へ伸ばして重ねる (足りない時だけ・ファイルの終わりまで)。重なり全体をクロスフェードにする
void crossfade(AudioClip& left, AudioClip& right, double shortest, bool atZeroCrossing)
{
    const double start = left.getStartPosition(), wanted = right.getStartPosition() + shortest;
    if (left.getEndPosition() < wanted)
    {
        const double length = left.getThumbnail().getTotalLength();
        const double end    = length > 0.0 ? juce::jmin(wanted, start + (length - left.getFileOffset())) : wanted;
        if (end > start + 0.01) left.setDuration(end - start);
    }
    // 両側に同じ長さ。先に両方の半分までに収めておかないと、短い方だけ縮められて左右で食い違う
    const double overlap = juce::jmin(left.getEndPosition() - right.getStartPosition(),
                                      left.getDuration() * 0.5, right.getDuration() * 0.5);
    if (overlap <= 0.001) return;
    double fadeOut = overlap, fadeIn = overlap;
    if (atZeroCrossing)   // フェードの角を、近くの音が 0 になる所へ少しだけ延ばす (プチッと鳴らないように)
    {
        fadeOut += ZeroCrossing::distance(left.getOrCreateReader(), left.getFileOffset() + left.getDuration() - overlap, true);
        fadeIn  += ZeroCrossing::distance(right.getOrCreateReader(), right.getFileOffset() + overlap, false);
        fadeOut = juce::jmin(fadeOut, left.getDuration() * 0.5);
        fadeIn  = juce::jmin(fadeIn, right.getDuration() * 0.5);
    }
    left.setFadeOutSecs(fadeOut);
    right.setFadeInSecs(fadeIn);
}
}

void TimelineView::applyCrossfadeToSelection(FadeOpMode mode)
{
    const double from = loopStartTV, to = loopEndTV;
    std::vector<FadeJob> jobs;
    if (hasSelectionRange())
    {
        for (auto& [track, lane] : getSelectionTargetLanes())   // 範囲の色が付いている行だけ
            if (mode == FadeOpMode::CrossfadeOnly) findJointsInRange(*lane, from, to, jobs);
            else                                   findEndsInRange(*lane, from, to, jobs);
    }
    else
    {
        if (selectedClip.valid()) findOverlapsWith(*selectedClip.clip, *selectedClip.lane, jobs);
        for (auto& r : extraSelections)
            if (r.valid()) findOverlapsWith(*r.clip, *r.lane, jobs);
    }
    if (jobs.empty()) return;

    // 続いたクロスフェードでは真ん中のクリップを 2 回変えるので、変える前の状態は最初の 1 回だけ控える
    using EditActions::ClipState;
    std::vector<ClipState> touched;
    auto remember = [&touched](AudioClip* c)
    {
        if (c == nullptr || std::any_of(touched.begin(), touched.end(), [c](const ClipState& s) { return s.clip == c; })) return;
        touched.emplace_back();
        touched.back().capture(c);
    };
    for (auto& j : jobs)
    {
        remember(j.left);
        remember(j.right);
        if      (j.right == nullptr) j.left->setFadeOutSecs(juce::jmax(0.001, j.left->getEndPosition() - from));
        else if (j.left == nullptr)  j.right->setFadeInSecs(juce::jmax(0.001, to - j.right->getStartPosition()));
        else                         crossfade(*j.left, *j.right, kMinCrossfadeSecs, appSettings.zeroCrossingFade);
    }

    // 何も変わらなければ「元に戻す」に積まない
    std::vector<ClipState> before, after;
    for (auto& old : touched)
    {
        ClipState now;
        now.capture(old.clip);
        if (! old.differsFrom(now, ClipState::kRounding)) { old.restore(); continue; }
        before.push_back(old);
        after.push_back(now);
    }
    if (after.empty()) return;

    if (undoManager)
    {
        undoManager->beginNewTransaction();
        undoManager->perform(new EditActions::ClipsPropertyAction(std::move(before), std::move(after), editChangeCb, clipResolver()));
    }
    else if (editChangeCb) editChangeCb();
    repaint();
}
