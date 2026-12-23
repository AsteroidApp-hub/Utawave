// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// タイムラインの行 (トラック × レーン) の描画。クリップ 1 つの描画は TimelineView_DrawClip.cpp

#include "TimelineView.h"
#include "TimelineDrawParts.h"
#include "../AppColours.h"
#include "../Tracks/MidiClip.h"
#include "../Tracks/TakeUsage.h"
#include "TextImageCache.h"

// クロスフェード視覚要素 (X カーブ / 端ハンドル) のアルファ減衰係数。重なりが画面上で
// 細い (= 縮小) ほど小さくして白い縦線が目立たないようにする。
static float crossfadeWidthVis(float overlapPx) noexcept
{
    return juce::jlimit(0.28f, 1.0f, (overlapPx + 1.0f) / 13.0f);
}

static std::vector<AudioClip*> inTimeOrder(const Lane& lane)
{
    std::vector<AudioClip*> sorted;
    for (const auto& c : lane.clips) sorted.push_back(c.get());
    std::sort(sorted.begin(), sorted.end(),
              [](AudioClip* a, AudioClip* b) { return a->getStartPosition() < b->getStartPosition(); });
    return sorted;
}

//==============================================================================
void TimelineView::drawTrackRows(juce::Graphics& g, juce::Rectangle<int> area)
{
    if (trackManager.getTrackCount() == 0)
    {
        g.setColour(AppColours::textDim);
        g.setFont(juce::FontOptions(13.0f));
        g.drawText("Add a track to get started.", area, juce::Justification::centred);
        return;
    }

    drawGrid(g, area);

    const auto clipBounds = g.getClipBounds();
    for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
    {
        const auto row = trackRow(ti);
        // 閉じたフォルダ配下 (高さ 0) は行ごと非表示。画面 / 描き直す範囲の外のトラックも描かない
        if (row.height <= 0
            || row.bottom() < area.getY()       || row.top > area.getBottom()
            || row.bottom() < clipBounds.getY() || row.top > clipBounds.getBottom()) continue;

        auto& track = *trackManager.getTrack(ti);
        const juce::Rectangle<int> bounds { area.getX(), row.top, area.getWidth(), row.height };
        if (track.isFolderTrack()) drawFolderRow(g, track, bounds);
        else                       drawTrackRow(g, track, bounds);
    }

    drawSelectedRange(g, area);
    drawSwipeRange(g);
    if (stretchActive) drawStretchPreview(g);

    // 再生バー (全トラックを貫通)
    const float phx = (float) positionToX(playheadSecs);
    if (phx >= 0 && phx <= area.getRight())
    {
        g.setColour(AppColours::playhead);
        g.drawLine(phx, (float) area.getY(), phx, (float) area.getBottom(), 2.0f);
    }
}

//==============================================================================
// 背景のグリッド線: 小節線 (明るめ) と GRID 設定の間隔の細線 (暗め)。GRID が Off のときは描かない。
// クリップの下に、全トラック共通で 1 回だけ描く (トラックごとに描くと高速スクロールでカクついた)
void TimelineView::drawGrid(juce::Graphics& g, juce::Rectangle<int> area)
{
    if (pixelsPerBeat <= 0.5 || appSettings.snapMode == SnapMode::Off) return;
    collectGridLines(area, g.getClipBounds().getX(), g.getClipBounds().getRight());

    // 縦範囲は可視コンテンツ上端〜最終トラック下端 (トラックの無い余白には引かない)
    const float top    = (float) area.getY();
    const float bottom = (float) juce::jmin(area.getBottom(), area.getY() + trackManager.getTotalHeight() - scrollY);
    if (bottom <= top) return;
    g.setColour(AppColours::rulerLine.withAlpha(0.08f));
    for (const float x : gridLineXScratch) g.drawLine(x, top, x, bottom, 1.0f);
    g.setColour(AppColours::rulerLineBright.withAlpha(0.15f));
    for (const float x : gridBarXScratch)  g.drawLine(x, top, x, bottom, 1.0f);
}

// [clipL, clipR] に入る線の X を gridBarXScratch / gridLineXScratch に集める (毎回確保しないようメンバを使い回す)。
// 小節/拍は途中の拍子・テンポ変更を反映する
void TimelineView::collectGridLines(juce::Rectangle<int> area, int clipL, int clipR)
{
    gridBarXScratch.clear();
    gridLineXScratch.clear();
    const double pxPerSec = pixelsPerBeat * (bpm / 60.0);
    // グリッド単位を「拍数」で表す (音価なので BPM に依らず一定。Bar=4 / Quarter=1 / Eighth=0.5 …)。
    const double unitBeats = snapModeUnitSecs(appSettings.snapMode, bpm) / juce::jmax(1e-9, 60.0 / juce::jmax(1.0, bpm));
    // Bar は小節線そのものがグリッドなので細線は出さない (単位が 4 拍固定で、6/4 等では小節中央に無意味な線が
    // 出てしまう)。画面間隔が狭すぎ (密集して塗りに見える) る場合も小節線のみにする。
    const bool subGrid = unitBeats > 1e-6 && appSettings.snapMode != SnapMode::Bar && unitBeats * pixelsPerBeat >= 6.0;
    const auto toX = [&](double secs) { return area.getX() + secs * pxPerSec - scrollX; };

    double t = 0.0;
    std::vector<double> beats;  // 小節内の各拍境界の時刻 (size n+1)
    for (int bar = 1; bar <= 100000; ++bar)
    {
        int n, d; ruler.getMeterAtBar1(bar, n, d);
        n = juce::jmax(1, n);
        beats.assign(1, t);
        for (int beat = 0; beat < n; ++beat)
            beats.push_back(t = TempoMap::advance(t, 1.0, bpm, appSettings.bpmChanges));

        const double x1 = toX(beats.front()), x2 = toX(t);
        if (x2 < area.getX()) continue;
        if (x1 > area.getRight()) break;
        if (x2 < clipL || x1 > clipR) continue;
        gridBarXScratch.push_back((float) x1);

        if (! subGrid) continue;
        for (double p = unitBeats; p < (double) n - 1e-6; p += unitBeats)   // 小節頭は小節線が担う
        {
            const int j = (int) p;   // 拍インデックス
            if (j >= n) break;
            const float x = (float) toX(TempoMap::advance(beats[(size_t) j], p - (double) j, bpm, appSettings.bpmChanges));
            if (x >= clipL && x <= clipR) gridLineXScratch.push_back(x);
        }
    }
}

//==============================================================================
// フォルダの行: 子トラックのクリップの範囲を帯で描く (閉じていても中身の分量が分かる)
void TimelineView::drawFolderRow(juce::Graphics& g, Track& folder, juce::Rectangle<int> bounds)
{
    g.setColour(folder.getColour().withAlpha(0.06f));
    g.fillRect(bounds);
    {
        juce::Graphics::ScopedSaveState saved(g);
        g.reduceClipRegion(bounds);
        for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
        {
            auto* child = trackManager.getTrack(ti);
            if (child == nullptr || child->getFolderParent() != &folder) continue;
            auto bar = [&](double start, double length)
            {
                const int x = (int) positionToX(start);
                const int w = juce::jmax(2, (int) (length * (bpm / 60.0) * pixelsPerBeat));
                if (x + w < bounds.getX() || x > bounds.getRight()) return;
                g.setColour(child->getColour().withAlpha(0.45f));
                g.fillRoundedRectangle((float) x, (float) (bounds.getY() + 6), (float) w, (float) juce::jmax(6, bounds.getHeight() - 12), 2.0f);
            };
            if (child->getLaneCount() > 0)
                for (const auto& c : child->getLane(0)->clips)
                    bar(c->getStartPosition(), c->getDuration());
            for (int i = 0; i < child->getMidiClipCount(); ++i)
                if (auto* c = child->getMidiClip(i))
                    bar(c->getStartPosition(), c->getDuration());
        }
    }
    g.setColour(AppColours::separator);
    g.drawLine((float) bounds.getX(), (float) bounds.getBottom(), (float) bounds.getRight(), (float) bounds.getBottom(), 1.0f);
}

void TimelineView::drawTrackRow(juce::Graphics& g, Track& track, juce::Rectangle<int> bounds)
{
    // 背景は paint() の fillAll で塗り済み。録音アーム中だけ赤みを重ねる
    if (track.isRecArmed())
    {
        g.setColour(AppColours::recRed.withAlpha(0.06f));
        g.fillRect(bounds);
    }
    for (int li = 0; li < track.getVisibleLaneCount(); ++li)
        drawLaneRow(g, track, li, bounds.withY(bounds.getY() + track.getLaneTop(li)).withHeight(track.getLaneRowHeight(li)));
    if (track.getLaneCount() > 0)
        drawCrossfadeHandles(g, *track.getLane(0), bounds.withHeight(track.getLaneRowHeight(0)));

    g.setColour(AppColours::separator);
    g.drawLine((float) bounds.getX(), (float) bounds.getBottom() - 1.0f, (float) bounds.getRight(), (float) bounds.getBottom() - 1.0f, 1.0f);
}

void TimelineView::drawLaneRow(juce::Graphics& g, Track& track, int laneIdx, juce::Rectangle<int> bounds)
{
    // レーン行の交互背景
    if (laneIdx % 2 == 1)
    {
        g.setColour(juce::Colours::white.withAlpha(0.025f));
        g.fillRect(bounds);
    }
    {
        juce::Graphics::ScopedSaveState saved(g);
        g.reduceClipRegion(bounds);
        drawLaneClips(g, track, laneIdx, bounds);
        if (laneIdx == 0 && track.isMidiTrack())
        {
            for (int i = 0; i < track.getMidiClipCount(); ++i)
                if (auto* clip = track.getMidiClip(i))
                    drawMidiClip(g, *clip, bounds, track.getColour());
            drawMidiRecording(g, track, bounds);
        }
        if (track.hasLiveRecording() && laneIdx == track.getLiveRecordingLaneIndex())
            drawLiveRecording(g, track, bounds);
    }
    // レーンの区切り線 (クリップの上に描く) と、左端の印 (左のトラック欄の字下げと対応する)
    if (laneIdx == 0) return;
    const float y = (float) bounds.getY();
    g.setColour(AppColours::background);
    g.drawLine((float) bounds.getX(), y, (float) bounds.getRight(), y, 2.0f);
    g.setColour(AppColours::separatorLight.withAlpha(0.6f));
    g.drawLine((float) bounds.getX(), y, (float) bounds.getRight(), y, 1.0f);
    g.setColour(track.getColour().withAlpha(0.4f));
    g.fillRect(bounds.getX(), bounds.getY() + 1, 4, bounds.getHeight() - 2);
}

void TimelineView::drawLaneClips(juce::Graphics& g, Track& track, int laneIdx, juce::Rectangle<int> bounds)
{
    auto* lane = track.getLane(laneIdx);
    if (lane == nullptr || lane->clips.empty()) return;

    for (const auto& clip : lane->clips)
    {
        // Lane 0 の重なり: 先にこのクリップの範囲を背景色で消し、後から描く (= 手前の) クリップだけを見せる
        if (laneIdx == 0 && lane->clips.size() > 1)
        {
            g.setColour(AppColours::trackBg);
            g.fillRect(clipLeftX(*clip), bounds.getY(), clipWidthPx(*clip), bounds.getHeight());
        }
        drawClip(g, *clip, bounds, track.getColour(), isClipInSelection(clip.get()), lane);
    }
    if (laneIdx > 0 && highlightUsedTakes)
        drawUsedTakeRanges(g, *lane, *track.getLane(0), bounds);
    // 重なりの X は全クリップの後に描く (ドラッグ中も出して、重なりの位置を確認できるように)
    drawCrossfadeOverlay(g, lane, bounds);
}

//==============================================================================
// MIDI 録音中の印 (録音待機中の MIDI トラック・録音開始 → 再生バー)。ノートは描かず範囲だけ示す
// (確定クリップは停止時に placeRecordedMidiClip が置く)
void TimelineView::drawMidiRecording(juce::Graphics& g, const Track& track, juce::Rectangle<int> bounds)
{
    if (! midiRecIndicator || ! track.isRecArmed() || playheadSecs <= midiRecIndicatorStart) return;
    const int x1 = (int) positionToX(midiRecIndicatorStart), x2 = (int) positionToX(playheadSecs);
    if (x2 <= x1) return;
    const auto r = bounds.withLeft(x1).withRight(x2).reduced(0, 1).toFloat();
    g.setColour(track.getColour().withAlpha(0.20f));
    g.fillRoundedRectangle(r, 2.0f);
    g.setColour(AppColours::recRed.withAlpha(0.9f));
    g.drawRoundedRectangle(r, 2.0f, 1.5f);
}

// 録音中の波形。バッファ先頭の lead (カウントイン/プリロール + レイテンシ補正分) は表に
// 出さず、R 押下位置 (recordingStartPos) から lead 以降の内容だけを描く。
// 右端はバッファ蓄積量でなく再生バーに追従させる: 補正込み表示では最新 comp 秒ぶんの内容がまだ
// バッファに届いていないため、バッファ由来の右端だと再生バーから comp だけ離れて見える
// (±300ms 設定で顕著)。枠は再生バーまで伸ばし、未到達部分は波形なし (draw が末尾で打ち切る)
void TimelineView::drawLiveRecording(juce::Graphics& g, Track& track, juce::Rectangle<int> bounds)
{
    const double start  = track.getRecordingStartPos();
    const double length = juce::jmax(0.0, playheadSecs - start);
    const juce::Rectangle<int> r { (int) positionToX(start), bounds.getY() + 1,
                                   juce::jmax(2, (int) (length * (bpm / 60.0) * pixelsPerBeat)), bounds.getHeight() - 2 };
    g.setColour(track.getColour().withAlpha(0.25f));
    g.fillRoundedRectangle(r.toFloat(), 2.0f);
    // 振幅は確定クリップと同じ縦ズーム係数 (新規録音はクリップゲイン 1.0)
    if (track.getLiveBuffer().getPeakCount() > 0 && length > 0.0)
        track.getLiveBuffer().draw(g, r.reduced(2, 4), track.getColour().brighter(0.9f), track.getLiveBufferLeadSecs(), length,
                                   sampleRate, juce::jlimit(0.05f, 4.0f, (float) waveformZoom));
    g.setColour(AppColours::recRed.withAlpha(0.9f));
    g.drawRoundedRectangle(r.toFloat(), 2.0f, 1.5f);
}

//==============================================================================
void TimelineView::drawCrossfadeOverlay(juce::Graphics& g, Lane* lane,
                                         juce::Rectangle<int> laneBounds)
{
    if (lane == nullptr || lane->clips.size() < 2) return;

    const double bps = bpm / 60.0;
    const int top    = laneBounds.getY() + 4;
    const int bottom = laneBounds.getBottom() - 4;
    const int height = bottom - top;
    if (height <= 0) return;

    // 開始位置順にソートし、隣接ペアだけを X 表示の対象にする (#L2)。全ペア O(n^2) で
    // 描くと 3 枚以上重ねたとき非隣接ペアにも X が出て、再生 (隣接境界のみ) と食い違う。
    const auto sorted = inTimeOrder(*lane);

    auto secToX = [&](double t){ return (float)(t * bps * pixelsPerBeat - scrollX); };

    for (size_t i = 0; i + 1 < sorted.size(); ++i)
    {
        AudioClip* clipA = sorted[i];
        AudioClip* clipB = sorted[i + 1];

        const double aEnd    = clipA->getEndPosition();
        const double bStart  = clipB->getStartPosition();
        // 重なり領域は「両クリップが存在する範囲」= [bStart, min(aEnd, bEnd)]。clipB が clipA に
        // 内包される (bEnd < aEnd) ケースで aEnd まで X を伸ばすと、clipB が無い所まで X が
        // 描かれてしまう。Lane0 オーバーレイ (path #2) と同じく終端を min(aEnd,bEnd) に揃える。
        const double ovEnd   = juce::jmin(aEnd, clipB->getEndPosition());
        const double overlap = ovEnd - bStart;
        if (overlap < kOverlapEpsilonSecs) continue;
        // 同一連続音声でも、重なり (overlap>1ms) と ≥30ms フェードがあればクロスフェードとして描く。
        // テイクを同位置に差し込んだ際の透過クロスフェード (線形カーブ) もここで X 表示する。
        // Alt+Click 分割は overlap=0 のため直前の overlap<0.001 で既に除外済み。

        const double fOutA = clipA->getFadeOutSecs();
        const double fInB  = clipB->getFadeInSecs();
        // 小さなデフォルトフェードは X 字として描かない
        // (意図的にユーザーが作成したクロスフェードのみ X 表示)
        if (fOutA < kCrossfadeFadeMinSecs && fInB < kCrossfadeFadeMinSecs) continue;

        // 重なり領域の画面 x 範囲 (両端の縦線ハンドル/選択領域に使う)
        const int xL = (int)(bStart * bps * pixelsPerBeat - scrollX);
        const int xR = (int)(ovEnd  * bps * pixelsPerBeat - scrollX);
        if (xR <= xL) continue;

        // 行内にクリップ (縦方向に隣の行へ漏れないように)
        g.saveState();
        g.reduceClipRegion(laneBounds);

        // クロスフェードは「重なり領域 [bStart, aEnd]」全体に corner-to-corner で X を描く。
        // 左右のフェード長 (fOutA / fInB) が setFade*Secs の個別クランプ (duration*0.5) 等で
        // 多少ずれても、描画は常に重なり領域いっぱいの対称な X になり、綺麗な X 字を保てる
        // (初心者にとって分かりやすい)。ここに来るのは入口ゲート (>=30ms) を通った「意図的な
        // クロスフェード」だけ。縮小 (ズームアウト) で重なりが細くなると X が縦線化して白く
        // 目立つため、crossfadeWidthVis で幅が狭いほどアルファを大きく落として控えめにする。
        const float xOvL  = secToX(bStart);
        const float xOvR  = secToX(ovEnd);
        const float ovVis = crossfadeWidthVis(xOvR - xOvL);
        if (ovVis > 0.001f)
        {
            if (fOutA > 0.001) TimelineDraw::fadeCurve(g, xOvL, xOvR - xOvL, (float) bottom, (float) height, false, clipA->getFadeOutCurve(), 0.42f * ovVis);
            if (fInB  > 0.001) TimelineDraw::fadeCurve(g, xOvL, xOvR - xOvL, (float) bottom, (float) height, true,  clipB->getFadeInCurve(),  0.42f * ovVis);
        }
        g.restoreState();

        // ── 両端の細い縦線ハンドル (重なり領域の両端。選択時は強調) ──
        const bool selected = (selectedCrossfade.valid()
                               && selectedCrossfade.clipA == clipA
                               && selectedCrossfade.clipB == clipB);
        juce::Colour handleColour = selected
                                      ? juce::Colour(0xffff8800).withAlpha(0.95f)
                                      : juce::Colours::white.withAlpha(0.22f * ovVis);
        const float lineW = selected ? 2.0f : 1.0f;
        g.setColour(handleColour);
        g.drawLine((float)xL, (float)(laneBounds.getY() + 2),
                   (float)xL, (float)(laneBounds.getBottom() - 2), lineW);
        g.drawLine((float)xR, (float)(laneBounds.getY() + 2),
                   (float)xR, (float)(laneBounds.getBottom() - 2), lineW);
    }
}

// Lane 0 のクロスフェードの範囲と、両端の掴む所 (縦バー)。X 字そのものは drawCrossfadeOverlay が描く
// (ここでも X を重ねると二重線で目立ちすぎるため、選択中の強調の時だけオレンジで描く)。
// autoCrossfade は「ドラッグ時に自動で作るか」の設定で、既にあるクロスフェードは OFF でも必ず出す
void TimelineView::drawCrossfadeHandles(juce::Graphics& g, const Lane& lane, juce::Rectangle<int> bounds)
{
    if (lane.clips.size() < 2) return;
    juce::Graphics::ScopedSaveState saved(g);
    g.reduceClipRegion(bounds);

    const auto sorted = inTimeOrder(lane);
    const int  top = bounds.getY(), h = bounds.getHeight();
    for (size_t i = 0; i + 1 < sorted.size(); ++i)
    {
        auto* a = sorted[i];
        auto* b = sorted[i + 1];
        // 実際に重なっていて、クロスフェードとして掴めるものだけ (カーソル / 掴む判定と同じ条件)
        if (a->getEndPosition() - b->getStartPosition() < kOverlapEpsilonSecs || ! isCrossfadeInteractive(a, b)) continue;
        const int left  = juce::jmax((int) positionToX(a->getStartPosition()), (int) positionToX(b->getStartPosition()));
        const int right = juce::jmin((int) positionToX(a->getEndPosition()),   (int) positionToX(b->getEndPosition()));
        if (right <= left) continue;

        // 重なりを控えめに暗くする (波形が透ける程度)
        g.setColour(juce::Colours::black.withAlpha(0.16f));
        g.fillRect(left, top, right - left, h);

        const bool selected = selectedCrossfade.valid() && selectedCrossfade.clipA == a && selectedCrossfade.clipB == b;
        const auto orange   = juce::Colour(0xffff8800);
        if (selected)
        {
            g.setColour(orange.withAlpha(0.9f));
            g.drawLine((float) left,  (float) (top + 2), (float) right, (float) (top + h - 2), 2.0f);
            g.drawLine((float) right, (float) (top + 2), (float) left,  (float) (top + h - 2), 2.0f);
            g.setColour(orange.withAlpha(0.6f));
            g.drawRect(juce::Rectangle<int>(left, top + 1, right - left, h - 2).toFloat(), 1.5f);
        }
        // 縮小で重なりが細いほど薄くし、白い縦線が目立たないようにする
        g.setColour(selected ? orange.withAlpha(0.85f)
                             : juce::Colours::white.withAlpha(0.16f * crossfadeWidthVis((float) (right - left))));
        g.fillRect(left - 2,  top + 2, 3, h - 4);
        g.fillRect(right - 1, top + 2, 3, h - 4);
    }
}

void TimelineView::drawUsedTakeRanges(juce::Graphics& g, const Lane& takeLane,
                                      const Lane& lane0, juce::Rectangle<int> laneBounds)
{
    const double pxPerSec = (bpm / 60.0) * pixelsPerBeat;
    const auto clipBounds = g.getClipBounds();
    if (!laneBounds.intersects(clipBounds)) return;
    for (const auto& clip : takeLane.clips)
    {
        if (clip == nullptr) continue;
        // 再生中は再生バー付近だけを毎フレーム描き直すので、見えていないクリップは判定しない
        const double cx1 = clip->getStartPosition() * pxPerSec - scrollX;
        const double cx2 = (clip->getStartPosition() + clip->getDuration()) * pxPerSec - scrollX;
        if (cx2 < clipBounds.getX() || cx1 > clipBounds.getRight()) continue;
        for (const auto& r : TakeUsage::usedRanges(*clip, lane0))
        {
            const int x1 = (int) std::floor(r.start * pxPerSec - scrollX);
            const int x2 = (int) std::ceil (r.end   * pxPerSec - scrollX);
            juce::Rectangle<int> rect { x1, laneBounds.getY() + 1,
                                        juce::jmax(2, x2 - x1), laneBounds.getHeight() - 2 };
            if (!rect.intersects(clipBounds)) continue;

            g.setColour(AppColours::takeInUse.withAlpha(0.07f));
            g.fillRect(rect);
            g.setColour(AppColours::takeInUse.withAlpha(0.55f));
            g.fillRect(rect.withHeight(2));
            g.setColour(AppColours::takeInUse.withAlpha(0.45f));
            g.drawRect(rect, 1);
        }
    }
}

void TimelineView::drawMidiClip(juce::Graphics& g, MidiClip& clip,
                                juce::Rectangle<int> laneBounds,
                                juce::Colour trackColour)
{
    const int cx = clipLeftX(clip);
    const int cw = clipWidthPx(clip);
    if (cx + cw < laneBounds.getX() || cx > laneBounds.getRight()) return;

    juce::Rectangle<int> r { cx, laneBounds.getY() + 1, cw, laneBounds.getHeight() - 2 };

    // 背景: トラック色を薄く重ねる
    g.setColour(trackColour.withAlpha(0.25f));
    g.fillRoundedRectangle(r.toFloat(), 2.0f);
    const bool isSelected = isMidiClipSelected(&clip);
    if (isSelected)
    {
        // 選択中: 明るい縁取り + 内側ハイライト
        g.setColour(juce::Colours::white.withAlpha(0.12f));
        g.fillRoundedRectangle(r.toFloat(), 2.0f);
        g.setColour(juce::Colours::white.withAlpha(0.95f));
        g.drawRoundedRectangle(r.toFloat().reduced(0.5f), 2.0f, 2.0f);
    }
    else
    {
        g.setColour(trackColour.withAlpha(0.7f));
        g.drawRoundedRectangle(r.toFloat(), 2.0f, 1.0f);
    }

    // ヘッダ: クリップ名 + "MIDI" ラベル（テキストキャッシュで blit）
    const int headerH = juce::jmin(14, r.getHeight() / 4);
    if (headerH >= 10)
    {
        g.setColour(trackColour.withAlpha(0.5f));
        g.fillRect(r.getX(), r.getY(), r.getWidth(), headerH);
        const juce::Rectangle<int> nameRect { r.getX() + 4, r.getY(), r.getWidth() - 8, headerH };
        if (nameRect.intersects(g.getClipBounds()))
        {
            const juce::String label = clip.getName().isEmpty() ? juce::String("MIDI") : clip.getName();
            TextImageCache::getInstance().drawText(g, label, nameRect,
                TimelineDraw::nameFont(), juce::Colours::white.withAlpha(0.85f),
                juce::Justification::centredLeft);
        }
    }

    // ノート描画（ピアノロール風）
    const auto noteArea = r.withTrimmedTop(headerH + 1).reduced(2, 2);
    if (noteArea.getHeight() < 8 || noteArea.getWidth() < 8) return;

    int minN, maxN;
    clip.getNoteRange(minN, maxN);
    if (maxN <= minN) maxN = minN + 1;
    const int noteRange = maxN - minN + 1;

    const auto& seq = clip.getSequence();
    const double clipDur = juce::jmax(0.001, clip.getDuration());

    // 描画可視 X 範囲（部分 repaint / クリップ範囲外の note を排除）
    const auto gClip = g.getClipBounds();
    const float visL = (float)gClip.getX();
    const float visR = (float)gClip.getRight();

    g.setColour(juce::Colours::white.withAlpha(0.85f));
    for (int i = 0; i < seq.getNumEvents(); ++i)
    {
        auto* ev = seq.getEventPointer(i);
        const auto& m = ev->message;
        if (!m.isNoteOn()) continue;

        // クリップ先頭からの時刻
        const double t0 = m.getTimeStamp();
        double t1 = t0 + 0.1;
        auto* off = ev->noteOffObject;
        if (off) t1 = off->message.getTimeStamp();

        // クリップの範囲外 (左端/右端を縮めて隠れた部分) のノートは描かない (鳴らさないので)
        if (t0 < 0.0 || t0 >= clipDur) continue;   // 先頭が範囲外のノートは鳴らない (appendPlayableEvents と同じ)
        const float x0 = (float)noteArea.getX() + (float)(t0 / clipDur) * noteArea.getWidth();
        const float x1 = (float)noteArea.getX() + (float)(juce::jmin(t1, clipDur) / clipDur) * noteArea.getWidth();
        // シーケンスは時刻順なので x0 が可視右端を越えたら以降全部スキップ
        if (x0 > visR) break;
        if (x1 < visL) continue;
        const float w  = juce::jmax(1.0f, x1 - x0);

        const int notePos = juce::jlimit(0, noteRange, maxN - m.getNoteNumber());
        const float y = (float)noteArea.getY() + (float)notePos / (float)noteRange * (float)noteArea.getHeight();
        const float h = juce::jmax(1.0f, (float)noteArea.getHeight() / (float)noteRange - 0.5f);

        g.fillRect(juce::Rectangle<float>(x0, y, w, h));
    }
}

//==============================================================================
// 選択範囲。行 (トラック / テイクレーン) を選んでいればその行だけ、選んでいなければ画面の縦全体
void TimelineView::drawSelectedRange(juce::Graphics& g, juce::Rectangle<int> area)
{
    if (loopEndTV <= loopStartTV + 0.001) return;
    int x1 = (int) positionToX(loopStartTV);
    int x2 = (int) positionToX(loopEndTV);
    if (x2 <= area.getX() || x1 >= area.getRight()) return;
    x1 = juce::jmax(x1, area.getX());
    x2 = juce::jmin(x2, area.getRight());

    int top = area.getY(), bottom = area.getBottom();
    float alpha = loopActiveTV ? 0.20f : 0.13f;
    if (const auto rows = getSelectionLaneRows(); rows.size() > 1)
    {
        // 行は画面上で連続しているので 1 つの四角で塗れる。Lane 0 で止めた選択はテイクレーンを覆わない
        top    = laneRow(rows.front().first, rows.front().second).top;
        bottom = laneRow(rows.back().first,  rows.back().second).bottom();
        alpha *= 1.4f;
    }
    else if (selectionFocusTrackIdx >= 0 && selectionFocusLaneIdx >= 0 && selectionFocusTrackIdx < trackManager.getTrackCount())
    {
        const auto row = laneRow(selectionFocusTrackIdx, selectionFocusLaneIdx);
        top    = row.top;
        bottom = row.bottom();
        alpha *= 1.4f;
    }
    const juce::Colour blue { 0xff5a8aaa };
    g.setColour(blue.withAlpha(alpha));
    g.fillRect(x1, top, x2 - x1, bottom - top);
    g.setColour(blue.withAlpha(0.7f));
    for (const int x : { x1, x2 })
        g.drawLine((float) x, (float) top, (float) x, (float) bottom, 1.0f);
}

// スワイプで採用中の範囲: 採用元のテイクを塗り、採用先 (Lane 0) は薄く
void TimelineView::drawSwipeRange(juce::Graphics& g)
{
    if (! swipeActive) return;
    const int ti = trackManager.indexOf(swipeTrack);
    if (ti < 0 || swipeTrack->getVisibleLaneCount() <= 1) return;

    double t1 = 0.0, t2 = 0.0;
    swipeRange(t1, t2);
    const int x1 = (int) positionToX(t1);
    const int x2 = juce::jmax(x1 + 1, (int) positionToX(t2));
    auto mark = [&](int laneIdx, float fill, float frame)
    {
        const auto row = laneRow(ti, laneIdx);
        const juce::Colour orange { 0xffffa040 };
        g.setColour(orange.withAlpha(fill));
        g.fillRect(x1, row.top, x2 - x1, row.height);
        g.setColour(orange.withAlpha(frame));
        g.drawRect(x1, row.top, x2 - x1, row.height, 1);
    };
    mark(swipeLaneIdx, 0.30f, 0.9f);
    mark(0,            0.10f, 0.6f);
}

// タイムストレッチのドラッグ中プレビュー: 元クリップ位置を暗く覆い、新しい尺の矩形へ
// 現在の波形をそのまま引き伸ばして描く (実際のレンダーは離した時に 1 回だけ)。
void TimelineView::drawStretchPreview(juce::Graphics& g)
{
    if (!stretchRef.valid() || !clipStillExists(stretchRef.clip)) return;
    const int ti = trackManager.indexOf(stretchRef.track);
    if (ti < 0) return;
    auto* track = stretchRef.track;
    auto* clip  = stretchRef.clip;

    const auto row = laneRow(ti, stretchRef.laneIdx);

    const double newDur   = stretchSpanDur * stretchPreviewRatio;
    const double newStart = stretchAnchorEnd ? juce::jmax(0.0, stretchOrigEnd - newDur) : stretchOrigStart;

    const int ox1 = (int) positionToX(stretchOrigStart), ox2 = (int) positionToX(stretchOrigEnd);
    const int nx1 = (int) positionToX(newStart),        nx2 = (int) positionToX(newStart + newDur);
    const juce::Rectangle<int> oldRect { ox1, row.top + 1, juce::jmax(1, ox2 - ox1), row.height - 2 };
    const juce::Rectangle<int> newRect { nx1, row.top + 1, juce::jmax(1, nx2 - nx1), row.height - 2 };
    const auto col = juce::Colour(0xffffa040);

    g.setColour(AppColours::trackBg.withAlpha(0.85f));
    g.fillRect(oldRect);
    g.setColour(track->getColour().withAlpha(0.35f));
    g.fillRoundedRectangle(newRect.toFloat(), 2.0f);
    if (clip->getThumbnail().getTotalLength() > 0.0)
        drawClipWaveform(g, *clip, newRect.reduced(0, 3), clip->getFileOffset(), clip->getDuration(),
                         juce::jlimit(0.05f, 4.0f, clip->getGain() * (float) waveformZoom),
                         track->getColour().brighter(0.9f).withAlpha(0.7f));
    g.setColour(col.withAlpha(0.9f));
    g.drawRoundedRectangle(newRect.toFloat(), 2.0f, 1.5f);

    const auto txt = juce::String(juce::roundToInt(stretchPreviewRatio * 100.0)) + "%";
    const auto badge = juce::Rectangle<int>(0, 0, 46, 16)
                           .withCentre({ newRect.getCentreX(), newRect.getY() + 12 });
    g.setColour(juce::Colours::black.withAlpha(0.7f));
    g.fillRoundedRectangle(badge.toFloat(), 3.0f);
    TextImageCache::getInstance().drawText(g, txt, badge, TimelineDraw::nameFont(), col,
                                           juce::Justification::centred);
}