// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave
// クリップの下側の角のドラッグ (伸縮)。ドラッグ中は見た目だけを変え、離した時に 1 回だけ作る (ClipStretchTools)

#include "TimelineView.h"
#include "../Edit/ClipStretchMath.h"

void TimelineView::beginClipStretch(const ClipRef& ref, bool anchorEnd)
{
    auto* c = ref.clip;
    const auto& st = c->getStretch();
    const auto span = ClipStretchMath::spanOf(c->getFileOffset(), c->getDuration(),
                                              st.isActive(), st.ratio, st.srcStart);
    stretchActive       = true;
    stretchRef          = ref;
    stretchAnchorEnd    = anchorEnd;
    stretchOrigStart    = c->getStartPosition();
    stretchOrigEnd      = c->getEndPosition();
    stretchSpanDur      = span.duration;
    stretchPreviewRatio = st.isActive() ? st.ratio : 1.0;
    repaint();
}

void TimelineView::updateClipStretch(const juce::MouseEvent& e)
{
    if (stretchSpanDur <= 0.0) return;
    if (isClickJitter(e))   // クリックの手ぶれでは伸縮しない (今の倍率のまま)
    {
        const auto& st = stretchRef.clip->getStretch();
        stretchPreviewRatio = st.isActive() ? st.ratio : 1.0;
        repaint();
        return;
    }
    const double raw = juce::jmax(0.0, xToPosition(e.x));
    const double t   = e.mods.isCommandDown() ? raw : snapTime(raw);
    const double newDur = stretchAnchorEnd ? (stretchOrigEnd - t) : (t - stretchOrigStart);
    stretchPreviewRatio = ClipStretchMath::ratioForDuration({ 0.0, stretchSpanDur }, newDur);
    repaint();
}

void TimelineView::finishClipStretch()
{
    stretchActive = false;
    const auto ref   = stretchRef;
    const double ratio = stretchPreviewRatio;
    const bool anchorEnd = stretchAnchorEnd;
    stretchRef = {};
    repaint();

    if (! ref.valid() || ! clipStillExists(ref.clip) || trackManager.indexOf(ref.track) < 0) return;
    const auto& st = ref.clip->getStretch();
    const double curRatio = st.isActive() ? st.ratio : 1.0;
    if (std::abs(ratio - curRatio) < 1.0e-4) return;   // 倍率が変わっていない = クリック

    // 変換はモーダル進捗ウィンドウを伴うため、マウスイベントの外 (次のメッセージ) で行う
    juce::MessageManager::callAsync(
        [safe = juce::Component::SafePointer<TimelineView>(this), ref, ratio, anchorEnd]
        {
            auto* tv = safe.getComponent();
            if (tv == nullptr || ! tv->clipStillExists(ref.clip)
                || tv->trackManager.indexOf(ref.track) < 0) return;
            tv->applyClipStretch(ref.track, ref.clip, ratio, anchorEnd);
        });
}
