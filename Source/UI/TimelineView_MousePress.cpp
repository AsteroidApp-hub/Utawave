// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 波形の上でマウスを押した時の処理。何を掴んだかを決め、動かす前の状態を控える

#include "TimelineView.h"
#include "../Localisation.h"

// クリップのこの場所を押すと何を掴むか (カーソルの形もこれで決まる)
TimelineView::DragMode TimelineView::getDragMode(const ClipRef& ref, int x, int y) const
{
    if (! ref.valid()) return DragMode::None;
    const auto row = laneRow(ref.trackIdx, ref.laneIdx);
    const ClipBox box { clipLeftX(*ref.clip), clipWidthPx(*ref.clip), row.top + 1, row.bottom() - 2 };
    for (const auto part : { &TimelineView::fadeHandleAt, &TimelineView::edgeAt, &TimelineView::gainAt })
        if (const auto mode = (this->*part)(ref, box, x, y); mode != DragMode::None) return mode;
    return toolAt(box, y);
}

TimelineView::DragMode TimelineView::fadeHandleAt(const ClipRef& ref, const ClipBox& box, int x, int y) const
{
    const auto& clip = *ref.clip;
    const double pps = bpm / 60.0 * pixelsPerBeat;

    // 上の 12px: フェードの三角
    if (y >= box.top && y < box.top + 12)
    {
        if (std::abs(x - (box.left + (int) (clip.getFadeInSecs() * pps))) <= kHandleHitPx)              return DragMode::FadeIn;
        if (std::abs(x - (box.left + box.width - (int) (clip.getFadeOutSecs() * pps))) <= kHandleHitPx) return DragMode::FadeOut;
    }

    // 自動クロスフェードが ON の時は、別の音声とくっついている端のフェードを、どの高さでも掴める
    if (! appSettings.autoCrossfade || ref.lane == nullptr) return DragMode::None;
    const auto joined = [&](double (AudioClip::*edge)() const, double at)
    {
        return std::any_of(ref.lane->clips.begin(), ref.lane->clips.end(), [&](const auto& other)
        {
            return other.get() != &clip && std::abs((other.get()->*edge)() - at) <= 0.002
                && ! AudioClip::isSameContinuousAudio(*other, clip);
        });
    };
    const auto isAt = [&](double secs) { return std::abs(x - (int) (secs * pps - scrollX)) <= kHandleHitPx; };
    const double start = clip.getStartPosition(), end = clip.getEndPosition();
    if (isAt(start + clip.getFadeInSecs()) && joined(&AudioClip::getEndPosition, start))   return DragMode::FadeIn;
    if (isAt(end - clip.getFadeOutSecs())  && joined(&AudioClip::getStartPosition, end))   return DragMode::FadeOut;
    return DragMode::None;
}

TimelineView::DragMode TimelineView::edgeAt(const ClipRef& ref, const ClipBox& box, int x, int y) const
{
    // 下の角 = 伸縮。ARA を使っているクリップではファイルを差し替えられないので出さない (キー変更と同じ)
    if (timeStretchEnabled && ! ref.clip->getAra().isActive() && box.width >= 24 && box.bottom - box.top >= 24
        && y >= box.bottom - kStretchHitPx && y <= box.bottom + 1)
    {
        if (x <= box.left + 10)             return DragMode::StretchLeft;
        if (x >= box.left + box.width - 10) return DragMode::StretchRight;
    }
    if (box.width >= 20)
    {
        if (x <= box.left + 8)             return DragMode::ResizeLeft;
        if (x >= box.left + box.width - 8) return DragMode::ResizeRight;
    }
    return DragMode::None;
}

TimelineView::DragMode TimelineView::gainAt(const ClipRef& ref, const ClipBox& box, int x, int y) const
{
    // 左下の dB の表示
    if (box.width >= 70 && box.bottom - box.top >= 30
        && juce::Rectangle<int>(box.left + 4, box.bottom - 13, 56, 12).contains(x, y))
        return DragMode::Gain;
    if (! appSettings.showClipGain) return DragMode::None;

    // 音量の線の点
    const int  middle = (box.top + box.bottom) / 2, half = (box.bottom - box.top) / 2;
    const auto base   = juce::Decibels::gainToDecibels(ref.clip->getGain(), -60.0f);
    for (const auto& p : ref.clip->getGainPoints())
        if (std::abs(x - (box.left + (int) (p.time * (bpm / 60.0) * pixelsPerBeat))) <= kHandleHitPx
            && std::abs(y - (middle - (int) (gainLineNorm(base + p.dB) * half))) <= kHandleHitPx)
            return DragMode::GainPoint;
    // 上下と左右の端を除いた所。押すと点を足す
    const bool inside = y >= box.top + 14 && y <= box.bottom - 14 && x > box.left + 8 && x < box.left + box.width - 8;
    return inside ? DragMode::GainPoint : DragMode::None;
}

TimelineView::DragMode TimelineView::toolAt(const ClipBox& box, int y) const
{
    if (appSettings.toolMode == ToolMode::Selection) return DragMode::Selection;
    // 両方のツール: 上半分 = 範囲選択、下半分 = 動かす (低い行では動かすだけ)
    const bool upperHalf = box.bottom - box.top >= 30 && y < (box.top + box.bottom) / 2;
    return appSettings.toolMode == ToolMode::Both && upperHalf ? DragMode::Selection : DragMode::Move;
}

// 波形クリップの右クリックメニュー。クリップの上でなければ false
bool TimelineView::openAudioClipMenu(const juce::MouseEvent& e)
{
    auto rcRef = getClipAt(e.x, e.y);
    if (rcRef.valid())
    {
        // メニュー表示は callAsync で 1 フレーム遅延させる。macOS では mouseDown 内で
        // 同期表示すると、直後の rightMouseUp や別ウィンドウから戻った直後のアクティベート
        // クリックが開いたばかりのモーダルを即閉じし、「右クリックメニューが出たり出なかったり」
        // になる。イベント対を drain してから開くことで安定する (MIDI/ルーラーも同様)
        juce::MessageManager::callAsync(
            [safe = juce::Component::SafePointer<TimelineView>(this), rcRef]
            {
                if (safe != nullptr)
                    if (const auto now = safe->locate(rcRef.clip); now.valid()) safe->showAudioClipContextMenu(now);
            });
        return true;
    }
    return false;
}

// 空白部クリック (Alt = 分割モードなので空白では何もしない)。
// Cmd は「グリッドスナップの一時解除」修飾として通す (Cmd+ドラッグで自由位置の範囲選択)
void TimelineView::pressOnEmptyArea(const juce::MouseEvent& e)
{
    // 範囲ツール (Selection or Both) なら時間範囲選択を開始
    if (appSettings.toolMode == ToolMode::Selection
        || appSettings.toolMode == ToolMode::Both)
    {
        // クリップ未選択でも DragMode::Selection を発動
        clearAllSelections();
        dragMode = DragMode::Selection;
        // 空エリアの場合はフォーカスレーンを y 位置から推定
        int trackIdx = -1, laneIdx = 0;
        rowUnder(e.y, trackIdx, laneIdx);
        selectionFocusTrackIdx    = trackIdx;
        selectionFocusLaneIdx     = laneIdx;
        selectionFocusTrackEndIdx = -1;   // 新しいドラッグはスパンを畳んで開始
        selectionFocusLaneEndIdx  = -1;
        // 既存範囲はクリア（mouseDrag で新規設定される）
        if (loopEndTV > loopStartTV + 0.001 && onSetSelectionRange)
            onSetSelectionRange(0.0, 0.0);
        // 再生バー追従 (Cmd 押下中はスナップを一時解除)
        if (appSettings.playheadFollowsSelection && onSeek)
            onSeek(e.mods.isCommandDown() ? dragStartSecs : snapTime(dragStartSecs));
        repaint();
        return;
    }

    // それ以外 → ラバーバンド（クリップ複数選択）
    clearAllSelections();
    rubberBandActive = true;
    rubberBandStart = { e.x, e.y };
    rubberBandEnd   = { e.x, e.y };
    repaint();
}

// Shift+Click → 追加選択（プライマリ単一選択を維持しつつ、複数選択に追加）
void TimelineView::toggleClipSelection(const ClipRef& ref)
{
    if (!selectedClip.valid())
    {
        selectedClip = ref;
    }
    else if (selectedClip.clip == ref.clip)
    {
        // 既に primary → 何もしない
    }
    else
    {
        // 既に extra にあるなら除去（トグル）、なければ追加
        bool found = false;
        for (auto it = extraSelections.begin(); it != extraSelections.end(); ++it)
            if (it->clip == ref.clip) { extraSelections.erase(it); found = true; break; }
        if (!found) extraSelections.push_back(ref);
    }
    dragMode = DragMode::None;
    notifySelectionChanged();  // Shift+クリックで primary が変わる場合があるため
    repaint();
}

// 見えている X だけを掴める (描く条件と同じ isCrossfadeInteractive)。右端 = 左のクリップの終わり /
// 左端 = 右のクリップの始まり / 間 = 重なりごと動かす
TimelineView::CrossfadeHit TimelineView::crossfadeAt(const ClipRef& ref, int x) const
{
    if (ref.lane == nullptr) return {};
    const auto toX = [this](double secs) { return (int) (secs * (bpm / 60.0) * pixelsPerBeat - scrollX); };
    for (auto& other : ref.lane->clips)
    {
        if (other.get() == ref.clip) continue;
        CrossfadeHit hit { ref.clip, other.get() };
        if (hit.right->getStartPosition() < hit.left->getStartPosition()) std::swap(hit.left, hit.right);
        const double from = hit.right->getStartPosition(), to = hit.left->getEndPosition();
        if (juce::jmin(to, hit.right->getEndPosition()) - from <= kOverlapEpsilonSecs
            || ! isCrossfadeInteractive(hit.left, hit.right)) continue;

        if      (std::abs(x - toX(to))   <= kXfadeHandleHitPx) hit.mode = DragMode::CrossfadeRight;
        else if (std::abs(x - toX(from)) <= kXfadeHandleHitPx) hit.mode = DragMode::CrossfadeLeft;
        else if (x > toX(from) && x < toX(to))                 hit.mode = DragMode::CrossfadeCenter;
        if (hit.mode != DragMode::None) return hit;
    }
    return {};
}

// 重なりの X を掴む。掴める X の上でなければ false
bool TimelineView::grabCrossfade(const juce::MouseEvent& e, const ClipRef& ref)
{
    const auto hit = crossfadeAt(ref, e.x);
    if (hit.mode == DragMode::None) return false;

    selectedClip.clear();
    selectedCrossfade.clipA = hit.left;
    selectedCrossfade.clipB = hit.right;
    crossfadeNeighbor = hit.left;
    clipOrigStart     = hit.right->getStartPosition();
    clipOrigEnd       = hit.left->getEndPosition();
    clipBOrigEnd      = hit.right->getEndPosition();
    origFileOffset    = hit.right->getFileOffset();
    dragMode          = hit.mode;
    // どの掴み方でも両方のフェードが変わるので、両方を控える (片方だけだと Undo で左右非対称になる)
    preDragStates = { ClipState::of(hit.left), ClipState::of(hit.right) };
    repaint();
    return true;
}

// 押したクリップを選ぶ (何も無い所なら選択を外す)
void TimelineView::selectPressedClip(const ClipRef& ref)
{
    // ── Phase 2: 通常のクリップ選択 ──
    // 既に複数選択中のクリップをドラッグした場合は selection を維持
    bool clickedClipInSelection = ref.valid() && isClipInSelection(ref.clip);
    if (!clickedClipInSelection)
    {
        // 別のクリップ（または空白）をクリック → selection をリセット
        extraSelections.clear();
        selectedClip = ref;
    }
    else if (selectedClip.clip != ref.clip)
    {
        // つかんだクリップを主選択にする (ドラッグは主選択を基準に動かすので、入れ替えないと
        // つかんでいないクリップが、つかんだクリップの位置へ飛んでしまう)
        for (auto& r : extraSelections)
            if (r.clip == ref.clip) { std::swap(r, selectedClip); break; }
    }

    // クリップのクリックで選択範囲（loop range）もクリア。
    // clickedClipInSelection (= 範囲が乗っている選択中クリップの別位置を再クリック) の場合も
    // 解除する。これをしないと「同じ波形の他の場所をクリックしても範囲が消えない」不具合になる。
    // 上半分の Selection ドラッグなら直後の mouseDrag で新しい範囲が即座に再設定される。
    if (ref.valid() && (loopEndTV > loopStartTV + 0.001))
    {
        if (onSetSelectionRange) onSetSelectionRange(0.0, 0.0);
        selectionFocusTrackIdx    = -1;
        selectionFocusLaneIdx     = -1;
        selectionFocusTrackEndIdx = -1;
        selectionFocusLaneEndIdx  = -1;
    }
    notifySelectionChanged();  // 選択クリップ確定 → ヘッダの採用ボタン活性を更新
}

// 範囲選択の始まりの行を決め、設定が ON なら再生バーを動かす
void TimelineView::seekOnPress(const juce::MouseEvent& e, const ClipRef& ref)
{
    // 範囲選択ドラッグはクリックしたクリップの (track, lane) をフォーカス対象に
    if (dragMode == DragMode::Selection)
    {
        selectionFocusTrackIdx    = ref.trackIdx;
        selectionFocusLaneIdx     = ref.laneIdx;
        selectionFocusTrackEndIdx = -1;   // 新しいドラッグはスパンを畳んで開始
        selectionFocusLaneEndIdx  = -1;
        // 再生バー追従: ドラッグ開始位置にシーク (Cmd 押下中はスナップを一時解除)
        if (appSettings.playheadFollowsSelection && onSeek)
            onSeek(e.mods.isCommandDown() ? dragStartSecs : snapTime(dragStartSecs));
    }
    // クリップを単純にクリック（Move/Selection以外の通常選択）した場合も、
    // 設定が ON なら再生バーをクリップ先頭に移動
    else if (appSettings.playheadFollowsSelection && onSeek
             && ref.valid() && dragMode == DragMode::Move)
    {
        onSeek(ref.clip->getStartPosition());
    }
}

// レーンの並びの最後 (= いちばん手前) へ移す
void TimelineView::bringToFront(Lane* lane, AudioClip* clip)
{
    if (lane == nullptr || clip == nullptr) return;
    auto& clips = lane->clips;
    for (auto it = clips.begin(); it != clips.end(); ++it)
    {
        if (it->get() == clip)
        {
            auto ptr = std::move(*it);
            clips.erase(it);
            clips.push_back(std::move(ptr));
            return;
        }
    }
}

// Move / Resize ドラッグ開始時、対象クリップを lane の末尾へ移動して描画順を上に。
// (ドラッグ中も他クリップの上に表示される)
void TimelineView::raisePressedClips(const ClipRef& ref)
{
    // 離した時に restorePreDragOrder で戻す
    preDragOrder.clear();
    auto rememberOrder = [this](Lane* lane)
    {
        if (lane == nullptr) return;
        for (auto& po : preDragOrder) if (po.first == lane) return;
        std::vector<AudioClip*> order;
        for (auto& cp : lane->clips) order.push_back(cp.get());
        preDragOrder.push_back({ lane, std::move(order) });
    };
    rememberOrder(ref.lane);
    for (auto& r : extraSelections) rememberOrder(r.lane);
    bringToFront(ref.lane, ref.clip);
    for (auto& r : extraSelections) bringToFront(r.lane, r.clip);
}

// GainPoint モード: 既存ポイントクリック or ライン上の新規追加。
// ここで完結したら true / 点を掴んだ (続けてドラッグする) なら false
bool TimelineView::pressOnGainLine(const juce::MouseEvent& e, const ClipRef& ref)
{
    const double bps_ = bpm / 60.0;
    auto& pts = ref.clip->getGainPointsRW();

    // クリップ座標
    const auto row2 = laneRow(ref.trackIdx, ref.laneIdx);
    int clipTopY2  = row2.top + 1;
    int clipBotY2  = row2.bottom() - 2;
    int clipMidY2  = (clipTopY2 + clipBotY2) / 2;
    int halfH2     = (clipBotY2 - clipTopY2) / 2;
    int cx2        = clipLeftX(*ref.clip);

    // 既存ポイントヒット
    const float baseDB = juce::Decibels::gainToDecibels(ref.clip->getGain(), -60.0f);
    int hitIndex = -1;
    for (size_t i = 0; i < pts.size(); ++i)
    {
        int px = cx2 + (int)(pts[i].time * bps_ * pixelsPerBeat);
        int py = clipMidY2 - (int)(gainLineNorm(baseDB + pts[i].dB) * halfH2);
        if (std::abs(e.x - px) <= kHandleHitPx && std::abs(e.y - py) <= kHandleHitPx) { hitIndex = (int)i; break; }
    }

    // Option+クリック = 削除
    if (hitIndex >= 0 && e.mods.isAltDown())
    {
        editClips({ ref.clip }, [&](AudioClip&) { pts.erase(pts.begin() + hitIndex); });
        dragMode = DragMode::None;
        return true;
    }

    if (hitIndex >= 0)
    {
        // 既存ポイントをドラッグ
        draggedGainPointIdx = hitIndex;
    }
    else
    {
        // ライン上クリック → 新規ポイント追加（既存エンベロープのdBを維持）
        double timeInClip = juce::jlimit(0.0, ref.clip->getDuration(),
                                          dragStartSecs - ref.clip->getStartPosition());
        // 現在のラインの上に置く（クリックYは無視）。ポイントの値はクリップゲインに掛かる
        // 増減なので、最初の 1 点は 0 dB = 足しただけでは音量が変わらない
        const float dB = ref.clip->getEnvelopeDBAt(timeInClip);
        size_t insertAt = 0;
        while (insertAt < pts.size() && pts[insertAt].time < timeInClip) ++insertAt;
        editClips({ ref.clip }, [&](AudioClip&) { pts.insert(pts.begin() + (std::ptrdiff_t) insertAt, GainPoint { timeInClip, dB }); });
        // ドラッグせず、追加だけ。再クリックで掴んで調整する流れ
        draggedGainPointIdx = -1;
        dragMode            = DragMode::None;
        // GAIN 編集中のポイント追加はここで完結させる。後段の分割 (Alt+クリック) へ
        // 抜けると「ポイント追加と同時にクリップ分割」が起きてしまうため return する。
        return true;
    }
    return false;
}

// 離した時に、動かす前と比べて Undo に積む (finishClipDrag)
void TimelineView::rememberBeforeDrag(const ClipRef& ref)
{
    preDragStates.clear();
    extraOrigStarts.clear();
    if (dragMode == DragMode::None || dragMode == DragMode::CrossfadeRight || dragMode == DragMode::Selection) return;
    preDragStates.push_back(ClipState::of(ref.clip));
    if (dragMode != DragMode::Move) return;
    for (auto& r : extraSelections)   // 選んでいる他のクリップも一緒に動く
    {
        preDragStates.push_back(ClipState::of(r.clip));
        extraOrigStarts.push_back(r.clip->getStartPosition());
    }
}

// Alt+Click (Mac は Option) = クリップ分割
void TimelineView::splitPressedClip(const ClipRef& ref)
{
    double splitSecs = dragStartSecs;
    double cs = ref.clip->getStartPosition();
    double ce = ref.clip->getEndPosition();

    restorePreDragOrder();   // 掴むために手前へ出した分を戻してから切る
    if (splitSecs > cs + 0.01 && splitSecs < ce - 0.01)
    {
        const auto beforeCut = CrossfadeKeeper::find(*ref.lane);
        undoManager->beginNewTransaction();
        undoManager->perform(new EditActions::ClipSplitAction(ref.lane, ref.clip, splitSecs, ref.track->getFormatManager(),
                                                              ref.track->getThumbnailCache(), editChangeCb, editBeforeChangeCb));
        keepCrossfades(*ref.lane, beforeCut);
        selectedClip.clear();
    }
    // Alt はカット専用モード。分割できない位置 (クリップ端付近など) でも、getDragMode が
    // 返した Resize/Move が dragMode に残っていると後続の mouseDrag が誤ってリサイズ/移動して
    // しまうため、分割の成否に関わらず必ず dragMode を無効化してから抜ける。
    preDragStates.clear();
    dragMode = DragMode::None;
    repaint();
}
