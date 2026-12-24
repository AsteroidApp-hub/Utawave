// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "TimelineView.h"
#include "../Localisation.h"
#include "../Audio/ImportFormats.h"
#include "../AppColours.h"
#include "GridSnapMath.h"
#include "../Tracks/MidiClip.h"
#include "WaveformImageBudget.h"

TimelineView::TimelineView(TrackManager& tm) : trackManager(tm)
{
    selection.onChanged = [this] { if (onSelectionChanged) onSelectionChanged(); };
    selection.onCleared = [this]   // 消えたクリップを指したままにしない。マウスの載っているものは、次に動いた時に決め直す
    {
        crossfadeNeighbor = nullptr;
        hoveredClip       = nullptr;
        hoveredHandle     = DragMode::None;
    };
    edit.onRedraw            = [this] { repaint(); };
    edit.onFilesChanged      = [this] { if (onWaveformRefreshNeeded) onWaveformRefreshNeeded(); };
    edit.onMidiWillBeRemoved = [this](MidiClip* c) { if (onMidiClipWillBeRemoved) onMidiClipWillBeRemoved(c); };
    edit.onMidiNotesChanged  = [this](MidiClip* c) { if (onMidiClipContentChanged) onMidiClipContentChanged(c); };
    edit.onMidiReplaced      = [this] { selection.refreshMidi(); };

    // paint() が fillAll で全面を塗るため不透明 (GPU コンポジットのブレンドを省く)。
    setOpaque(true);

    // ルーラーのシーククリックを TimelineView → MainComponent へ伝達
    ruler.onSeek = [this](double seconds)
    {
        setPlayheadPosition(seconds);
        if (onSeek) onSeek(seconds);
    };

    // ルーラーを上下ドラッグして横方向ズーム
    ruler.onZoomDragged = [this](double newPpb, double centerTime, int centerXLocal)
    {
        zoomAround(newPpb, centerTime, centerXLocal);
        deferWavesWhileZooming();
    };

    addAndMakeVisible(ruler);

    auto styleBar = [](juce::ScrollBar& bar)
    {
        bar.setColour(juce::ScrollBar::backgroundColourId, AppColours::panelBg);
        bar.setColour(juce::ScrollBar::thumbColourId,      AppColours::separator);
    };
    styleBar(hScrollBar); styleBar(vScrollBar);
    hScrollBar.addListener(this);
    vScrollBar.addListener(this);
    addAndMakeVisible(hScrollBar);
    addAndMakeVisible(vScrollBar);

    // ── ズームボタン (Cmd+スクロールと同等、再生バー起点) ──
    auto styleZoomBtn = [](juce::TextButton& b)
    {
        b.setColour(juce::TextButton::buttonColourId,  AppColours::buttonBg);
        b.setColour(juce::TextButton::textColourOffId, AppColours::text);
        b.setWantsKeyboardFocus(false);
    };
    styleZoomBtn(hZoomOutBtn);
    styleZoomBtn(hZoomInBtn);
    styleZoomBtn(hZoomResetBtn);
    styleZoomBtn(vZoomOutBtn);
    styleZoomBtn(vZoomInBtn);
    styleZoomBtn(vZoomResetBtn);
    hZoomOutBtn.setTooltip(tr(u8"横方向を縮小 (再生バー中心)"));
    hZoomInBtn .setTooltip(tr(u8"横方向を拡大 (再生バー中心)"));
    hZoomResetBtn.setTooltip(tr(u8"横ズームをリセット (全体表示)"));
    vZoomOutBtn.setTooltip(tr(u8"波形振幅を縮小"));
    vZoomInBtn .setTooltip(tr(u8"波形振幅を拡大"));
    vZoomResetBtn.setTooltip(tr(u8"波形振幅をリセット"));
    hZoomOutBtn.onClick = [this] { applyHorizontalZoomStep(-1.0); };
    hZoomInBtn .onClick = [this] { applyHorizontalZoomStep(+1.0); };
    hZoomResetBtn.onClick = [this] { zoomToFitAll(); };
    vZoomOutBtn.onClick = [this] { applyVerticalZoomStep(-1.0); };
    vZoomInBtn .onClick = [this] { applyVerticalZoomStep(+1.0); };
    vZoomResetBtn.onClick = [this] { resetVerticalZoom(); };
    addAndMakeVisible(hZoomOutBtn);
    addAndMakeVisible(hZoomInBtn);
    addAndMakeVisible(hZoomResetBtn);
    addAndMakeVisible(vZoomOutBtn);
    addAndMakeVisible(vZoomInBtn);
    addAndMakeVisible(vZoomResetBtn);

    // ※ 過去は startTimerHz(60) で常時 repaint していたが、停止中も含めて CPU を浪費していたため廃止。
    //    プレイヘッドの移動は setPlayheadPosition() が直接、必要な縦帯だけ repaint する。
}

TimelineView::~TimelineView()
{
    stopTimer();
    hScrollBar.removeListener(this);
    vScrollBar.removeListener(this);
}

void TimelineView::timerCallback()
{
    // 横ズーム / 高速横スクロールが止まったら、抑止していた波形キャッシュ再生成を解禁して
    // 1 度だけ綺麗に再描画する (巨大クリップの帯が新しい位置/倍率で鮮明に描き直される)。
    if (zoomActive || deferBigClipRegen)
    {
        zoomActive = false;
        deferBigClipRegen = false;
        repaint();
    }
    stopTimer();
}

// 横スクロール中は巨大クリップ (Path-2) の重い帯再生成 (fillPath) を一切走らせず、既存帯を
// blit して滑らかに流す。スクロールが止まって 80ms 後にタイマーが 1 度だけ綺麗に再生成する。
// 速度に依らず必ず遅延するので、しきい値チューニング (デバイス差・速度ゆらぎ) に頼らず常に
// 滑らか。スクロール毎にタイマーを延長するので、止まるまで途中で再生成 = 一瞬のカクつきが
// 起きない (帯の外は一時的に stale/空白になるが、止まれば追従描画される。多くの DAW と同じ挙動)。
void TimelineView::noteHorizontalScroll()
{
    deferBigClipRegen = true;
    startTimer(80);
}

//==============================================================================
// ヒットテスト
//==============================================================================

juce::Rectangle<int> TimelineView::getContentArea() const
{
    return getLocalBounds()
               .withTrimmedTop(rulerHeight())
               .withTrimmedRight(scrollLaneSize)
               .withTrimmedBottom(scrollLaneSize);
}

double TimelineView::maxPixelsPerBeat() const
{
    // 最大ズーム = 約 4 拍がビュー幅に収まる所 (contentW / 4 拍)。これ以上の拡大は
    // 描画が重くなる割に用途が無いため制限する。レイアウト前 (幅 ~0) はハード上限を返し、
    // プロジェクトロード時の復元値を不当に潰さない。
    const double w = (double) getContentArea().getWidth();
    if (w < 50.0) return 200000.0;
    return juce::jlimit(50.0, 200000.0, w * 0.25);
}

TimelineView::RowSpan TimelineView::trackRow(int trackIdx) const
{
    const auto* t = trackManager.getTrack(trackIdx);
    return { getContentArea().getY() + trackManager.getTrackY(trackIdx) - scrollY,
             t != nullptr ? t->getTotalHeight() : 0 };
}

TimelineView::RowSpan TimelineView::laneRow(int trackIdx, int laneIdx) const
{
    const int top = trackRow(trackIdx).top;
    if (const auto* t = trackManager.getTrack(trackIdx))
        return { top + t->getLaneTop(laneIdx), t->getLaneRowHeight(laneIdx) };
    return { top, 0 };
}

bool TimelineView::rowUnder(int y, int& trackIdx, int& laneIdx) const
{
    const int relY = y - getContentArea().getY() + scrollY;
    const int t    = relY < 0 ? -1 : trackManager.trackAtY(relY);
    if (t < 0) return false;
    trackIdx = t;
    laneIdx  = trackManager.getTrack(t)->getLaneAtY(relY - trackManager.getTrackY(t));
    return true;
}

ClipRef TimelineView::getClipAt(int mouseX, int mouseY) const
{
    auto area = getContentArea();
    if (!area.contains(mouseX, mouseY)) return {};

    const double bps = bpm / 60.0;
    int ti = -1, li = -1;
    if (! rowUnder(mouseY, ti, li)) return {};
    const auto row   = laneRow(ti, li);
    auto*      track = trackManager.getTrack(ti);
    auto*      lane  = li < track->getLaneCount() ? track->getLane(li) : nullptr;
    if (lane == nullptr || mouseY < row.top + 1 || mouseY >= row.bottom() - 1) return {};

    // 逆順で検索（後から追加されたクリップ = 上に表示 = 優先）
    for (int ci = (int)lane->clips.size() - 1; ci >= 0; --ci)
    {
        auto* clip = lane->clips[(size_t)ci].get();
        const int cx = clipLeftX(*clip);
        const int cw = clipWidthPx(*clip);
        if (mouseX < cx || mouseX >= cx + cw) continue;

        ClipRef ref;
        ref.track    = track;
        ref.lane     = lane;
        ref.clip     = clip;
        ref.trackIdx = ti;
        ref.laneIdx  = li;
        return ref;
    }
    return {};
}


double TimelineView::positionToX(double seconds) const
{
    return seconds * (bpm / 60.0) * pixelsPerBeat - scrollX;
}

double TimelineView::xToPosition(int x) const
{
    return (x + scrollX) / ((bpm / 60.0) * pixelsPerBeat);
}

void TimelineView::repaintTimeRange(double startSec, double endSec)
{
    // setPlayheadPosition と同じ座標系 (positionToX = コンテンツ x = コンポーネント x)。
    // 縦は全トラック行を覆う full height、横は対象範囲だけに絞る。
    const int x1 = (int) positionToX(startSec) - 2;
    const int x2 = (int) positionToX(endSec)   + 3;
    const int left = juce::jmin(x1, x2);
    const int w    = juce::jmax(1, juce::jmax(x1, x2) - left);
    repaint(left, 0, w, getHeight());
}

void TimelineView::repaintRecordingArea()
{
    // 録音中のライブ波形が描かれるトラック行 (録音開始 → 現在の波形末尾) だけを repaint。
    // 全面 repaint だと 20Hz で全トラックを再描画してちらつくため、領域を絞る。
    auto area = getContentArea();
    const double bps = bpm / 60.0;
    for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
    {
        auto* tr = trackManager.getTrack(ti);
        if (!tr || !tr->hasLiveRecording()) continue;
        const auto row = trackRow(ti);
        const double startSecs = tr->getRecordingStartPos();
        // 録音バーの右端は再生バーに追従する (drawTrackRows の isLiveLane ブロックと同じ)。
        // バッファ由来の長さも max で含め、負リード (内容を遅く描く) でも取りこぼさない
        const double durSecs   = juce::jmax(0.0, playheadSecs - startSecs,
            tr->getLiveBuffer().getDurationSeconds(sampleRate) - tr->getLiveBufferLeadSecs());
        int x1 = (int)(startSecs * bps * pixelsPerBeat - scrollX) - 2;
        int x2 = (int)((startSecs + durSecs) * bps * pixelsPerBeat - scrollX) + 6;
        x1 = juce::jmax(area.getX(), x1);
        x2 = juce::jmin(area.getRight(), x2);
        if (x2 > x1) repaint(x1, row.top, x2 - x1, row.height);
    }

    // MIDI 録音インジケータ (アーム済み MIDI トラック行の録音開始 → 再生バー) も伸びる領域を
    // 部分 repaint する (MIDI のみの録音ではライブ波形レーンが無く上のループを通らないため)
    if (midiRecIndicator)
        for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
        {
            auto* tr = trackManager.getTrack(ti);
            if (!tr || !tr->isMidiTrack() || !tr->isRecArmed()) continue;
            const auto row = trackRow(ti);
            if (row.height <= 0) continue;
            int x1 = (int)(midiRecIndicatorStart * bps * pixelsPerBeat - scrollX) - 2;
            int x2 = (int)(playheadSecs * bps * pixelsPerBeat - scrollX) + 6;
            x1 = juce::jmax(area.getX(), x1);
            x2 = juce::jmin(area.getRight(), x2);
            if (x2 > x1) repaint(x1, row.top, x2 - x1, row.height);
        }
}

void TimelineView::repaintLiveLeadingEdge()
{
    // 再生バー付近の先端帯 (marginSecs) だけを repaint する。ここに新着波形が載るので、
    // vblank ごとに描き直せば波形の先端が滑らかな再生バーに密着して追従する。draw は
    // clip 域 (この帯) だけをパス化するため、録音が長くなってもコストは帯幅で頭打ち。
    // marginSecs はレイテンシ補正 (手動 ±300ms + デバイス往復) と 20Hz 量子化を余裕を持って覆う。
    auto area = getContentArea();
    const double bps = bpm / 60.0;
    constexpr double marginSecs = 0.5;
    for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
    {
        auto* tr = trackManager.getTrack(ti);
        if (!tr || !tr->hasLiveRecording()) continue;
        const auto row = trackRow(ti);
        const double startSecs = tr->getRecordingStartPos();
        const double endSecs   = juce::jmax(startSecs, playheadSecs);
        const double leftSecs  = juce::jmax(startSecs, endSecs - marginSecs);
        int x1 = (int)(leftSecs * bps * pixelsPerBeat - scrollX) - 2;
        int x2 = (int)(endSecs  * bps * pixelsPerBeat - scrollX) + 6;
        x1 = juce::jmax(area.getX(), x1);
        x2 = juce::jmin(area.getRight(), x2);
        if (x2 > x1) repaint(x1, row.top, x2 - x1, row.height);
    }
}

double TimelineView::snapTime(double secs) const
{
    // 変拍子/途中テンポ変更対応: 描画グリッド (drawTrackRows) と同じ歩進で
    // 「小節頭 + 小節内サブグリッド」へスナップする (GridSnapMath に一本化)。
    // 旧実装の固定間隔 round は 5/4 等の小節頭に吸着できなかった
    return snapTimeWithTempoMap(secs, appSettings.bpmChanges);
}

double TimelineView::snapTimeWithTempoMap(double secs, const std::vector<BpmChange>& changes) const
{
    return GridSnapMath::snapToGrid(secs, appSettings.snapMode, bpm, changes,
                                    appSettings.meterNumerator,
                                    appSettings.meterChanges);
}

void TimelineView::setPlayheadPosition(double seconds)
{
    if (std::abs(seconds - playheadSecs) < 1e-4) return;  // 微小変化はスキップ

    const double bps = bpm / 60.0;
    const int oldX = (int)(playheadSecs * bps * pixelsPerBeat - scrollX);
    const int newX = (int)(seconds      * bps * pixelsPerBeat - scrollX);

    playheadSecs = seconds;
    ruler.setPlayheadX(seconds * bps * pixelsPerBeat);

    // 旧位置と新位置を覆う細い縦帯だけを repaint（全面 repaint を回避）
    const int x1 = juce::jmin(oldX, newX) - 2;
    const int x2 = juce::jmax(oldX, newX) + 3;
    repaint(juce::Rectangle<int>(x1, 0, x2 - x1, getHeight()));
}

void TimelineView::refresh()
{
    selection.refresh();
    selection.refreshMidi();
    vScrollBar.setRangeLimits(0.0, (double) scrollableHeight());
    vScrollBar.setCurrentRange(scrollY, getHeight() - rulerHeight() - scrollLaneSize);
    repaint();
}

void TimelineView::setScrollY(int y)
{
    scrollY = y;
    repaint();
}

void TimelineView::setBpm(double b)
{
    bpm = b;
    ruler.setBpm(b);
    // ルーラーは再生バーをピクセル位置で持つので、テンポが変わったら渡し直す
    ruler.setPlayheadX(playheadSecs * (bpm / 60.0) * pixelsPerBeat);
    // BPM 変更で playhead のピクセル位置が変わるため、旧位置の残像を消すには
    // 全面 repaint が必要 (setPlayheadPosition の差分 repaint だけだと旧位置の
    // ゴーストが残る)
    repaint();
}

void TimelineView::trimWaveformImages()
{
    std::vector<WaveformImageBudget::Entry> entries;
    std::vector<AudioClip::WaveformCache*> caches;
    trackManager.forEachAudioClip([&](AudioClip& c)
    {
        auto& wc = c.getWaveformCache();
        if (const auto bytes = wc.imageBytes(); bytes > 0)
        {
            entries.push_back({ wc.lastDrawnMs, bytes });
            caches.push_back(&wc);
        }
        return true;
    });
    for (auto i : WaveformImageBudget::chooseEvictions(entries, waveformImageBudgetBytes,
                                                       juce::Time::getMillisecondCounter()))
        caches[i]->releaseImages();
}

void TimelineView::paint(juce::Graphics& g)
{
    g.fillAll(AppColours::trackBg);

    auto content = getLocalBounds()
                       .withTrimmedTop(rulerHeight())
                       .withTrimmedRight(scrollLaneSize)
                       .withTrimmedBottom(scrollLaneSize);
    // ルーラーへのめり込みを防止: コンテンツ領域でクリップ
    g.saveState();
    g.reduceClipRegion(content);
    drawTrackRows(g, content);
    g.restoreState();

    // 新しく波形画像を作った描画のあとだけ、合計がメモリ上限を超えていないか確かめる
    if (waveImagesGrew)
    {
        waveImagesGrew = false;
        trimWaveformImages();
    }

    // 切る位置の線 (Option を押している間)
    if (showCutLine && content.contains(cutLineX, content.getCentreY()))
    {
        g.setColour(juce::Colour(0xffffe066).withAlpha(0.9f));
        g.drawLine((float)cutLineX, (float)content.getY(),
                   (float)cutLineX, (float)content.getBottom(), 1.5f);
        g.fillEllipse((float)cutLineX - 3.0f, (float)content.getY() + 4.0f, 6.0f, 6.0f);
    }

    // Move ドラッグ中、別トラックの上にいたらゴースト表示
    if (dragMode == DragMode::Move && selection.primary.valid()
        && dragHoverTrackIdx >= 0
        && (dragHoverTrackIdx != selection.primary.trackIdx
            || dragHoverLaneIdx != selection.primary.laneIdx))
    {
        if (trackManager.getTrack(dragHoverTrackIdx) != nullptr)
        {
            const auto row = laneRow(dragHoverTrackIdx, dragHoverLaneIdx);
            const double bps = bpm / 60.0;
            int cx = clipLeftX(*selection.primary.clip);
            int cw = clipWidthPx(*selection.primary.clip);
            juce::Rectangle<int> ghostRect { cx, row.top + 1, cw, row.height - 2 };

            g.saveState();
            g.reduceClipRegion(content);

            // 背景
            g.setColour(selection.primary.track->getColour().withAlpha(0.4f));
            g.fillRoundedRectangle(ghostRect.toFloat(), 2.0f);

            // 波形
            if (selection.primary.clip->getThumbnail().getTotalLength() > 0.0)
            {
                double fo = selection.primary.clip->getFileOffset();
                float vz = juce::jlimit(0.05f, 4.0f,
                    1.0f * selection.primary.clip->getGain() * (float)waveformZoom);
                drawClipWaveform(g, *selection.primary.clip, ghostRect.reduced(0, 4),
                    fo, selection.primary.clip->getDuration(), vz,
                    selection.primary.track->getColour().brighter(0.9f).withAlpha(0.5f));
            }

            // オレンジの枠線
            g.setColour(juce::Colour(0xffff8800).withAlpha(0.85f));
            g.drawRoundedRectangle(ghostRect.toFloat(), 2.0f, 2.0f);

            g.restoreState();
        }
    }

    // ラバーバンド範囲選択の枠
    if (rubberBandActive)
    {
        int x1 = juce::jmin(rubberBandStart.x, rubberBandEnd.x);
        int x2 = juce::jmax(rubberBandStart.x, rubberBandEnd.x);
        int y1 = juce::jmin(rubberBandStart.y, rubberBandEnd.y);
        int y2 = juce::jmax(rubberBandStart.y, rubberBandEnd.y);
        juce::Rectangle<int> rb { x1, y1, x2 - x1, y2 - y1 };
        g.setColour(juce::Colour(0xff5a8aaa).withAlpha(0.15f));
        g.fillRect(rb);
        g.setColour(juce::Colour(0xff5a8aaa).withAlpha(0.8f));
        g.drawRect(rb.toFloat(), 1.0f);
    }
}


void TimelineView::resized()
{
    auto b = getLocalBounds();
    constexpr int zoomBtnSize = 18;   // +/- ボタンの正方形サイズ

    ruler.setBounds(b.removeFromTop(rulerHeight()).withTrimmedRight(zoomBtnSize));

    // 右側: vScrollBar (上、幅 zoomBtnSize) + +/-/リセット ボタン (下)
    auto rightCol = b.removeFromRight(zoomBtnSize);
    auto rightBottom = rightCol.removeFromBottom(zoomBtnSize * 3 + scrollBarSize)
                                .withTrimmedBottom(scrollBarSize);
    vZoomInBtn   .setBounds(rightBottom.removeFromTop(zoomBtnSize));
    vZoomOutBtn  .setBounds(rightBottom.removeFromTop(zoomBtnSize));
    vZoomResetBtn.setBounds(rightBottom.removeFromTop(zoomBtnSize));
    vScrollBar.setBounds(rightCol);

    // 下側: hScrollBar (左) + +/-/リセット ボタン (右、ボタン高さに合わせて行を高く)
    auto bottomRow = b.removeFromBottom(zoomBtnSize);
    auto rightZoomArea = bottomRow.removeFromRight(zoomBtnSize * 3);
    hZoomOutBtn  .setBounds(rightZoomArea.removeFromLeft(zoomBtnSize));
    hZoomInBtn   .setBounds(rightZoomArea.removeFromLeft(zoomBtnSize));
    hZoomResetBtn.setBounds(rightZoomArea);
    // hScrollBar は元の細い高さで中央に
    const int sbTop = bottomRow.getY() + (zoomBtnSize - scrollBarSize) / 2;
    hScrollBar.setBounds(bottomRow.getX(), sbTop, bottomRow.getWidth(), scrollBarSize);

    ruler.setPixelsPerBeat(pixelsPerBeat);
    ruler.setPlayheadX(playheadSecs * (bpm / 60.0) * pixelsPerBeat);
    ruler.setScrollX(scrollX);

    // ── スクロール範囲: 実コンテンツの末尾 + 30 秒余裕、最低 5 分まで保証 ──
    const double minLenSec = 300.0;            // 最低でも 5 分は保証
    const double extraSec  = 30.0;             // 末尾に少しスクロール余白
    const double totalSec  = juce::jmax(minLenSec, trackManager.getContentEndSeconds() + extraSec);
    const double totalPx   = totalSec * (bpm / 60.0) * pixelsPerBeat;
    hScrollBar.setRangeLimits(0.0, totalPx);
    hScrollBar.setCurrentRange(scrollX, b.getWidth());

    vScrollBar.setRangeLimits(0.0, (double) scrollableHeight());
    vScrollBar.setCurrentRange(scrollY, b.getHeight());
}

void TimelineView::scrollBarMoved(juce::ScrollBar* bar, double newRange)
{
    if (bar == &hScrollBar)
    {
        noteHorizontalScroll();  // スクロール中は巨大クリップの帯再生成を遅延 (止まってから再生成)
        scrollX = newRange;
        ruler.setScrollX(scrollX);
    }
    else
    {
        scrollY = (int)newRange;
        if (onVerticalScroll) onVerticalScroll(scrollY);
    }
    repaint();
}


bool TimelineView::isInterestedInFileDrag(const juce::StringArray& files)
{
    for (auto& f : files)
        if (ImportFormats::isAudioFile(f) || ImportFormats::isMidiFile(f)) return true;
    return false;
}

void TimelineView::fileDragEnter(const juce::StringArray&, int, int)
{
    fileDragActive = true;
    repaint();
}

void TimelineView::fileDragExit(const juce::StringArray&)
{
    fileDragActive = false;
    fileDragHoverTrack = -1;
    repaint();
}

void TimelineView::filesDropped(const juce::StringArray& files, int x, int y)
{
    fileDragActive = false;
    fileDragHoverTrack = -1;

    auto area = getContentArea();
    int relY = y - area.getY() + scrollY;
    // 小節バーの上などトラックの並んでいない所は新規トラック扱い (縦にスクロールしていると、
    // 小節バーの裏に隠れて見えないトラックに入ってしまうため)
    int targetTrackIdx = y >= area.getY() && y < area.getBottom() ? trackManager.trackAtY(relY) : -1;
    // フォルダ/アプリケーショントラックへは音声を置けない (クリップを持たない) → 新規トラック扱い
    if (targetTrackIdx >= 0)
        if (auto* tt = trackManager.getTrack(targetTrackIdx);
            tt && (tt->isFolderTrack() || tt->isAppCaptureTrack()))
            targetTrackIdx = -1;

    // ドロップ位置の時間
    double dropTime = juce::jmax(0.0, xToPosition(x));
    dropTime = snapTime(dropTime);

    // MIDI とオーディオを仕分け。MIDI は専用ハンドラへ個別に、オーディオは 1 つの進捗
    // ウィンドウでまとめて変換 → 配置する (複数ドロップでもウィンドウは 1 つ)。
    juce::Array<juce::File> audioFiles;
    for (auto& f : files)
    {
        juce::File file(f);
        if (!file.existsAsFile()) continue;

        if (ImportFormats::isMidiFile(f))
        {
            if (onImportMidi) onImportMidi(file, dropTime);
            continue;
        }
        // 一緒にドロップされた取り込めないファイル (テキスト等) は無視する (エラーを出さない)
        if (ImportFormats::isAudioFile(f))
            audioFiles.add(file);
    }

    if (!audioFiles.isEmpty() && onImportAudioFiles)
        onImportAudioFiles(audioFiles, dropTime, targetTrackIdx);   // 変換 + 配置 + refresh を委譲

    repaint();
}
