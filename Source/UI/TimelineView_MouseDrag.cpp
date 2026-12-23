// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 波形の上でマウスを動かしている間の処理。掴んだもの (DragMode) ごとに 1 つずつ

#include "TimelineView.h"
#include "../Tracks/MidiClip.h"

namespace
{
// 重なりの長さに合わせて、両側に同じ長さのフェードを入れる (#M1)。両クリップの半分までに抑えてから
// 入れないと、片方だけ縮められて左右非対称になり、描画 (対称な X) と実音 (レベルの落ち込み) がずれる。
// 重なりが無くなったらクロスフェードを解除する
void setCrossfade(AudioClip* left, AudioClip* right, double overlap)
{
    const double xf = overlap > 0.001 ? juce::jmin(overlap, left->getDuration() * 0.5, right->getDuration() * 0.5) : 0.0;
    left->setFadeOutSecs(xf);
    right->setFadeInSecs(xf);
}
}

// 囲んで選ぶ
void TimelineView::dragRubberBand(const juce::MouseEvent& e)
{
    rubberBandEnd = { e.x, e.y };
    // 範囲内のクリップを選択
    clearAllSelections();
    const double bps_ = bpm / 60.0;
    int x1 = juce::jmin(rubberBandStart.x, rubberBandEnd.x);
    int x2 = juce::jmax(rubberBandStart.x, rubberBandEnd.x);
    int y1 = juce::jmin(rubberBandStart.y, rubberBandEnd.y);
    int y2 = juce::jmax(rubberBandStart.y, rubberBandEnd.y);

    bool primarySet = false;
    for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
    {
        auto* track = trackManager.getTrack(ti);
        for (int li = 0; li < track->getVisibleLaneCount(); ++li)   // 閉じたフォルダの中は 0 行
        {
            const auto row = laneRow(ti, li);
            if (row.bottom() < y1 || row.top > y2) continue;
            auto* lane = track->getLane(li);
            if (!lane) continue;
            for (auto& cPtr : lane->clips)
            {
                auto* c = cPtr.get();
                int cx_ = (int)(c->getStartPosition() * bps_ * pixelsPerBeat - scrollX);
                int cw_ = juce::jmax(4, (int)(c->getDuration() * bps_ * pixelsPerBeat));
                if (cx_ + cw_ < x1 || cx_ > x2) continue;
                ClipRef ref;
                ref.track = track; ref.lane = lane; ref.clip = c;
                ref.trackIdx = ti; ref.laneIdx = li;
                if (!primarySet) { selectedClip = ref; primarySet = true; }
                else extraSelections.push_back(ref);
            }
        }
    }
    repaint();
    notifySelectionChanged();  // ラバーバンド選択確定 → 採用ボタン活性を更新
}

// リサイズ端のスナップ: GRID 設定に従う (snapTime は GRID Off なら恒等)。Cmd (Mac)/Ctrl
// 押下中は一時的にスナップを外して微調整できるようにする。
double TimelineView::snapEdge(const DragStep& step, double t) const
{
    return step.noSnap ? t : snapTime(t);
}

// 左端を動かしたクリップの音量カーブを、音に対して動かさない (ドラッグ前の形から毎回作る)
void TimelineView::keepEnvelopeInPlace(AudioClip* c, double shift)
{
    for (auto& st : preDragStates)
        if (st.clip == c && ! st.gainPoints.empty())
            c->getGainPointsRW() = AudioClip::trimmedEnvelope(st.gainPoints, shift);
}

// クリップの移動
void TimelineView::dragMove(const juce::MouseEvent& e, const DragStep& step)
{
    // Cmd (Mac) / Ctrl 押下中は左右（時間）を固定し、トラック間の上下移動だけを許す。
    // 別トラックへ「同じ位置のまま」移し替えたいときのため。
    const bool lockHorizontal = e.mods.isCommandDown() || step.jitter;
    // プライマリの新しい位置（snap適用）
    double newStart = clipOrigStart;
    if (! lockHorizontal)
    {
        newStart = juce::jmax(0.0, clipOrigStart + step.delta);
        newStart = snapTime(newStart);
    }
    double effectiveDelta = newStart - clipOrigStart;
    // 複数選択はそろって動かす: 左へは「いちばん左のクリップが曲頭に着くまで」に抑える
    // (1 つずつ 0 で止めると、主クリップより左のクリップが曲頭で重なって間隔が崩れていた)
    {
        double minOrig = clipOrigStart;
        for (size_t i = 0; i < extraSelections.size() && i < extraOrigStarts.size(); ++i)
            minOrig = juce::jmin(minOrig, extraOrigStarts[i]);
        if (effectiveDelta < -minOrig)
        {
            effectiveDelta = -minOrig;
            newStart = clipOrigStart + effectiveDelta;
        }
    }
    selectedClip.clip->setStartPosition(newStart);
    for (size_t i = 0; i < extraSelections.size() && i < extraOrigStarts.size(); ++i)
    {
        double newPos = juce::jmax(0.0, extraOrigStarts[i] + effectiveDelta);
        extraSelections[i].clip->setStartPosition(newPos);
    }

    // 縦方向のホバー先トラック/レーンを判定
    dragHoverTrackIdx = -1;
    dragHoverLaneIdx  = 0;
    rowUnder(e.y, dragHoverTrackIdx, dragHoverLaneIdx);
}

void TimelineView::dragResizeLeft(const DragStep& step)
{
    // 左端ドラッグ：開始位置を動かし右端は固定。開始位置を GRID にスナップ (Cmd で一時解除)。
    // fileOffset が 0 未満にならないよう、引き伸ばし上限を制限
    // タイムラインの 0 秒より前にも出さない (移動やクロスフェードの左端と同じ)
    double minStart = juce::jmin(juce::jmax(0.0, clipOrigStart - origFileOffset),
                                 clipOrigEnd - 0.05);
    double newStart = step.jitter ? clipOrigStart
                             : juce::jlimit(minStart, clipOrigEnd - 0.05, snapEdge(step, clipOrigStart + step.delta));
    double newFO    = origFileOffset + (newStart - clipOrigStart);
    double newDur   = clipOrigEnd - newStart;
    selectedClip.clip->setStartPosition(newStart);
    selectedClip.clip->setFileOffset(juce::jmax(0.0, newFO));
    selectedClip.clip->setDuration(newDur);
    keepEnvelopeInPlace(selectedClip.clip, newStart - clipOrigStart);
}

void TimelineView::dragResizeRight(const DragStep& step)
{
    // 右端ドラッグ：終了位置を GRID にスナップ (Cmd で一時解除)、尺をファイル長で制限。
    double fileLen = selectedClip.clip->getThumbnail().getTotalLength();
    double maxDur  = (fileLen > 0.0)
                     ? fileLen - selectedClip.clip->getFileOffset()
                     : clipOrigEnd - clipOrigStart;
    maxDur = juce::jmax(0.05, maxDur);  // jlimit の下限 0.05 を下回らないよう保証 (下限>上限の反転防止)
    double newEnd  = snapEdge(step, clipOrigEnd + step.delta);
    double newDur  = step.jitter ? clipOrigEnd - clipOrigStart
                            : juce::jlimit(0.05, maxDur, newEnd - clipOrigStart);
    selectedClip.clip->setDuration(newDur);
}

// クロスフェードの右端 (左クリップの終わり) を動かす
void TimelineView::dragCrossfadeRight(const DragStep& step)
{
    if (crossfadeNeighbor == nullptr) return;
    AudioClip* cb = selectedCrossfade.valid() ? selectedCrossfade.clipB
                    : (selectedClip.valid() ? selectedClip.clip : nullptr);
    if (!cb) return;
    // 左クリップは音声ファイルの終わりより先へは伸ばさない (右端リサイズと同じ制限。
    // 超えると音の無い区間がフェードアウトの対象になる)
    const double fileLen = crossfadeNeighbor->getThumbnail().getTotalLength();
    const double fileEnd = (fileLen > 0.0)
        ? crossfadeNeighbor->getStartPosition() + fileLen - crossfadeNeighbor->getFileOffset()
        : juce::jmax(clipOrigEnd, crossfadeNeighbor->getEndPosition());
    const double lo = crossfadeNeighbor->getStartPosition() + 0.05;
    const double hi = juce::jmax(lo, juce::jmin(cb->getEndPosition() - 0.01, fileEnd));
    double newEnd = juce::jlimit(lo, hi, clipOrigEnd + step.delta);
    crossfadeNeighbor->setDuration(newEnd - crossfadeNeighbor->getStartPosition());
    setCrossfade(crossfadeNeighbor, cb, newEnd - cb->getStartPosition());
}

// クロスフェードの左端 (右クリップの始まり) を動かす
void TimelineView::dragCrossfadeLeft(const DragStep& step)
{
    auto* clipB = selectedCrossfade.clipB;
    if (! selectedCrossfade.valid() || crossfadeNeighbor == nullptr) return;
    const double minNewStart = juce::jmax(0.0, clipOrigStart - origFileOffset);
    const double maxNewStart = clipBOrigEnd - 0.05;
    const double newStart    = juce::jlimit(minNewStart, maxNewStart,
                                            clipOrigStart + step.delta);
    const double shift       = newStart - clipOrigStart;
    clipB->setStartPosition(newStart);
    clipB->setFileOffset(origFileOffset + shift);
    clipB->setDuration(clipBOrigEnd - newStart);
    keepEnvelopeInPlace(clipB, shift);
    setCrossfade(crossfadeNeighbor, clipB, clipOrigEnd - newStart);
}

// クロスフェードを丸ごと動かす
void TimelineView::dragCrossfadeCentre(const DragStep& step)
{
    if (!crossfadeNeighbor) return;

    AudioClip* clipB = selectedCrossfade.valid()
                       ? selectedCrossfade.clipB
                       : (selectedClip.valid() ? selectedClip.clip : nullptr);

    if (selectedCrossfade.valid() && clipB)
    {
        // ── 選択状態: オーバーラップ幅を保ったまま両クリップを同量シフト ──
        // clip B の右端は固定したまま start と fileOffset と duration を調整

        // clip A のファイル実尺から右移動上限
        double fileLen    = crossfadeNeighbor->getThumbnail().getTotalLength();
        double maxByFileA = (fileLen > 0.0)
                            ? crossfadeNeighbor->getStartPosition()
                              + fileLen - crossfadeNeighbor->getFileOffset()
                            : 1e9;
        // clip B の右端を固定するため、newBStart < clipBOrigEnd - 0.05
        double maxByClipB = clipBOrigEnd - 0.05 - clipOrigStart;

        // 左移動下限: clip B の fileOffset / start が負にならない
        // clip A も最低 0.05 秒は残す (左へ動かし過ぎて A の長さが 0 になるのを防ぐ)
        double minDelta = juce::jmax(juce::jmax(-origFileOffset, -clipOrigStart),
                                     crossfadeNeighbor->getStartPosition() + 0.05 - clipOrigEnd);
        double maxDelta = juce::jmin(maxByFileA - clipOrigEnd, maxByClipB);
        // どちらのクリップもクロスフェードの 2 倍より短くしない (短いとフェードが重なりより
        // 短くなって音が急に変わり、さらに動かすと相手のクリップを飲み込んでしまう)
        const double overlap = clipOrigEnd - clipOrigStart;
        minDelta = juce::jmax(minDelta, juce::jmin(0.0, crossfadeNeighbor->getStartPosition() + 2.0 * overlap - clipOrigEnd));
        maxDelta = juce::jmin(maxDelta, juce::jmax(0.0, clipBOrigEnd - 2.0 * overlap - clipOrigStart));
        if (maxDelta < minDelta) maxDelta = minDelta;

        double clampedDelta = juce::jlimit(minDelta, maxDelta, step.delta);

        // clip A の終端を移動
        crossfadeNeighbor->setDuration(
            clipOrigEnd + clampedDelta - crossfadeNeighbor->getStartPosition());

        // clip B: start + fileOffset + duration を更新して右端を維持
        double newBStart    = clipOrigStart + clampedDelta;
        double newFO        = origFileOffset + clampedDelta;
        double newBDuration = clipBOrigEnd - newBStart;
        if (newBStart >= 0.0 && newFO >= 0.0 && newBDuration > 0.05)
        {
            clipB->setStartPosition(newBStart);
            clipB->setFileOffset(newFO);
            clipB->setDuration(newBDuration);  // 右端固定
            keepEnvelopeInPlace(clipB, clampedDelta);
        }
    }
    else
    {
        // ── 非選択（ハンドルドラッグ）: clip A の終端のみ調整 ──
        double fileLen   = crossfadeNeighbor->getThumbnail().getTotalLength();
        double maxByFile = (fileLen > 0.0)
                           ? crossfadeNeighbor->getStartPosition()
                             + fileLen - crossfadeNeighbor->getFileOffset()
                           : 1e9;
        double maxByClipB = clipB ? clipB->getEndPosition() - 0.01 : 1e9;
        double newAEnd = juce::jlimit(
            crossfadeNeighbor->getStartPosition() + 0.05,
            juce::jmin(maxByFile, maxByClipB),
            clipOrigEnd + step.delta);
        crossfadeNeighbor->setDuration(newAEnd - crossfadeNeighbor->getStartPosition());
    }
}

void TimelineView::dragGain(const juce::MouseEvent& e)
{
    // 縦ドラッグでクリップゲインを調整（4px = 1dB、上=大）
    double deltaY  = e.getDistanceFromDragStartY();
    float  origDB  = juce::Decibels::gainToDecibels(origClipGain, -60.0f);
    float  newDB   = juce::jlimit(-60.0f, 12.0f, origDB - (float)(deltaY * 0.25));
    float  newGain = juce::Decibels::decibelsToGain(newDB, -60.0f);
    selectedClip.clip->setGain(newGain);
}

void TimelineView::dragSelection(const juce::MouseEvent& e, const DragStep& step)
{
    // クリップ上半分のドラッグで選択範囲（ループ範囲）を更新。
    // Cmd (Mac)/Ctrl 押下中はグリッドスナップを一時解除して自由位置で選択
    // (リサイズと同じ操作感。ドラッグ途中の押下/解放にも追従する)
    double t1 = dragStartSecs;
    double t2 = step.curSec;
    if (t1 > t2) std::swap(t1, t2);
    if (! step.noSnap)
    {
        t1 = snapTime(t1);
        t2 = snapTime(t2);
    }

    // 縦方向: ドラッグ先の行 (トラック, 可視レーン) までスパンを広げる
    // (複数トラック / 複数テイクレーンまたぎ選択)。アンカー (フォーカス) は
    // mouseDown の行のまま、もう一端だけを更新する。Lane 0 で止めれば
    // テイクレーンは含まれない。トラック域の外は端の行へクランプ。
    if (selectionFocusTrackIdx >= 0)
    {
        auto area = getContentArea();
        int  relY = e.y - area.getY() + scrollY;
        int  endT = -1, endL = -1;
        if (laneRowAtY(relY, endT, endL))
        {
            if (endT == selectionFocusTrackIdx
                && endL == juce::jmax(0, selectionFocusLaneIdx))
            {
                selectionFocusTrackEndIdx = -1;   // アンカー行に戻った = 単一行
                selectionFocusLaneEndIdx  = -1;
            }
            else
            {
                selectionFocusTrackEndIdx = endT;
                selectionFocusLaneEndIdx  = endL;
            }
        }
    }

    if (onSetSelectionRange) onSetSelectionRange(t1, t2);
}

// 音量の線の点を動かす
void TimelineView::dragGainPoint(const juce::MouseEvent& e, const DragStep& step)
{
    if (!selectedClip.valid() || draggedGainPointIdx < 0) return;
    auto& pts = selectedClip.clip->getGainPointsRW();
    if (draggedGainPointIdx >= (int)pts.size()) return;

    // 現在マウス位置 → クリップ内時刻 / dB
    double timeInClip = juce::jlimit(0.0, selectedClip.clip->getDuration(),
                                      step.curSec - selectedClip.clip->getStartPosition());
    // Y → dB
    const auto row2 = laneRow(selectedClip.trackIdx, selectedClip.laneIdx);
    int clipMidY2   = row2.top + row2.height / 2;
    int halfH2      = (row2.height - 4) / 2;
    // 縦マッピング: 上=norm+1(+12dB)、中央=0(0dB)、下=norm-1(-60dB)
    float norm = juce::jlimit(-1.0f, 1.0f,
                               -(float)(e.y - clipMidY2) / juce::jmax(1, halfH2));
    float dB = (norm >= 0.0f) ? (norm * 12.0f) : (norm * 60.0f);

    pts[draggedGainPointIdx].time = timeInClip;
    // 線は「クリップゲイン + ポイント」の高さで描いているので、ポイントにはその差を入れる
    pts[draggedGainPointIdx].dB   = juce::jlimit(-60.0f, 60.0f,
        dB - juce::Decibels::gainToDecibels(selectedClip.clip->getGain(), -60.0f));

    // 時間順を維持: 隣接ポイントとの順序が崩れたら入れ替え
    while (draggedGainPointIdx > 0
           && pts[draggedGainPointIdx].time < pts[draggedGainPointIdx - 1].time)
    {
        std::swap(pts[draggedGainPointIdx], pts[draggedGainPointIdx - 1]);
        --draggedGainPointIdx;
    }
    while (draggedGainPointIdx < (int)pts.size() - 1
           && pts[draggedGainPointIdx].time > pts[draggedGainPointIdx + 1].time)
    {
        std::swap(pts[draggedGainPointIdx], pts[draggedGainPointIdx + 1]);
        ++draggedGainPointIdx;
    }
}
