// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 表示の拡大・縮小とスクロール (ホイール / ボタン / ルーラーの縦ドラッグ)

#include "TimelineView.h"

// 横の拡大率と位置を変える。ルーラーとスクロールバーも同じ値にそろえる
void TimelineView::showAt(double newPixelsPerBeat, double newScrollX)
{
    pixelsPerBeat = newPixelsPerBeat;
    scrollX       = juce::jmax(0.0, newScrollX);
    ruler.setPlayheadX(playheadSecs * (bpm / 60.0) * pixelsPerBeat);
    ruler.setPixelsPerBeat(pixelsPerBeat);
    ruler.setScrollX(scrollX);
    hScrollBar.setCurrentRange(scrollX, hScrollBar.getCurrentRangeSize(), juce::dontSendNotification);   // 知らせると描き直しが 2 回になる
    resized();
    repaint();
}

// secs の時刻が、表示の左から x の所に来るように拡大率を変える
void TimelineView::zoomAround(double newPixelsPerBeat, double secs, double x)
{
    const double ppb = juce::jlimit(1.0, maxPixelsPerBeat(), newPixelsPerBeat);
    showAt(ppb, secs * (bpm / 60.0) * ppb - x);
}

// 続けて拡大している間は波形を作り直さず、前の画像を伸び縮みさせて描く。止まって少ししてからタイマーが描き直す
void TimelineView::deferWavesWhileZooming()
{
    zoomActive = true;
    startTimer(70);
}

// ボタン: 再生バーを画面の中央に置いて 2 倍 / 半分
void TimelineView::applyHorizontalZoomStep(double steps)
{
    zoomAround(pixelsPerBeat * std::pow(2.0, steps), playheadSecs, getContentArea().getWidth() * 0.5);
}

void TimelineView::zoomToFitAll()
{
    const double width = (double) getContentArea().getWidth();
    if (width <= 0.0) return;
    const double margin = 2.0 * juce::jmax(1, appSettings.meterNumerator);   // 2 小節分
    const double beats  = juce::jmax(8.0, trackManager.getContentEndSeconds() * (bpm / 60.0) + margin);
    showAt(juce::jlimit(1.0, 2000.0, width / beats), 0.0);
}

void TimelineView::applyVerticalZoomStep(double steps)
{
    waveformZoom = juce::jlimit(0.1, 6.0, waveformZoom * std::pow(1.5, steps));
    repaint();
}

void TimelineView::resetVerticalZoom()
{
    waveformZoom = 1.0;   // ピーク 0dB がレーンの高さいっぱい
    repaint();
}

// ── 縦のスクロール ──
int TimelineView::scrollableHeight() const { return juce::jmax(400, trackManager.getTotalHeight() + 200); }   // 末尾に余白

int TimelineView::maxScrollY() const
{
    return juce::jmax(0, scrollableHeight() - getContentArea().getHeight());
}

void TimelineView::scrollVerticallyTo(int y)
{
    y = juce::jlimit(0, maxScrollY(), y);
    if (y == scrollY) return;
    scrollY = y;
    vScrollBar.setCurrentRange(scrollY, vScrollBar.getCurrentRangeSize());
    if (onVerticalScroll) onVerticalScroll(scrollY);
    repaint();
}

// 行の先頭から先頭へ送る (テイクリストを開いていればテイク 1 つずつ)。steps > 0 = 下
void TimelineView::scrollByTracks(int steps)
{
    if (trackManager.getTrackCount() <= 0 || steps == 0) return;
    const int bottom = maxScrollY();
    std::vector<int> stops;
    for (int i = 0; i < trackManager.getTrackCount(); ++i)
        for (int l = 0; l < trackManager.getTrack(i)->getVisibleLaneCount(); ++l)
        {
            const int y = trackManager.getTrackY(i) + trackManager.getTrack(i)->getLaneTop(l);
            if (l == 0 || y <= bottom) stops.push_back(y);
        }
    if (stops.empty() || stops.back() < bottom) stops.push_back(bottom);

    int current = 0;   // 今の位置か、そのすぐ上の行
    while (current + 1 < (int) stops.size() && stops[(size_t) current + 1] <= scrollY) ++current;
    if (steps < 0 && stops[(size_t) current] != scrollY) ++current;   // 行の途中にいる時の「1 つ上」= その行の先頭
    scrollVerticallyTo(stops[(size_t) juce::jlimit(0, (int) stops.size() - 1, current + steps)]);
}

// トラックの上の部分 (テイクを除く) が見えるまで、最小限だけ動かす
void TimelineView::scrollTrackIntoView(int trackIdx)
{
    const auto* track = trackManager.getTrack(trackIdx);
    const int viewH = getContentArea().getHeight();
    if (track == nullptr || track->getTotalHeight() <= 0 || viewH <= 0) return;   // 閉じたフォルダの中は動かさない
    const int top = trackManager.getTrackY(trackIdx);
    const int end = top + juce::jmin(track->getMainHeight(), viewH);
    if (top < scrollY)              scrollVerticallyTo(top);
    else if (end > scrollY + viewH) scrollVerticallyTo(end - viewH);
}

// ── ホイール ──
void TimelineView::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    // Shift を押していると、OS が縦の動きを横として渡すことがある
    const double larger = std::abs(w.deltaY) > std::abs(w.deltaX) ? w.deltaY : w.deltaX;
    if (e.mods.isShiftDown() && e.mods.isAltDown())                                    applyVerticalZoomStep(larger);
    else if (e.mods.isCommandDown())                                                   wheelZoom(e.x, w.deltaY);
    else if (e.mods.isShiftDown() || std::abs(w.deltaX) > std::abs(w.deltaY))          wheelSideways(std::abs(w.deltaX) > std::abs(w.deltaY) ? w.deltaX : w.deltaY);
    else if (std::abs(w.deltaY) > 1.0e-4)                                              wheelRows(w.deltaY);
    repaint();
}

void TimelineView::wheelZoom(int mouseX, double delta)
{
    // 1 目盛り (macOS では約 0.19) で約 2 倍。拡大の幅が 5 桁あるので、足し算ではなく掛け算で変える
    constexpr double kGain = 5.3;
    const auto   area = getContentArea();
    const double ppb  = pixelsPerBeat * std::pow(2.0, delta * kGain);
    if (appSettings.zoomToMousePosition)
    {
        const int x = juce::jlimit(0, juce::jmax(0, area.getWidth() - 1), mouseX - area.getX());
        zoomAround(ppb, xToPosition(x), x);
    }
    else zoomAround(ppb, playheadSecs, area.getWidth() * 0.5);
    deferWavesWhileZooming();
}

void TimelineView::wheelSideways(double delta)
{
    scrollX = juce::jmax(0.0, scrollX - delta * 200.0);
    ruler.setScrollX(scrollX);
    hScrollBar.setCurrentRange(scrollX, hScrollBar.getCurrentRangeSize(), juce::dontSendNotification);
    zoomActive = false;         // 直前の拡大の「作り直さない」が残っていると、動かした先の端が一瞬空く
    noteHorizontalScroll();
}

// 動かした量に比べて行を送る。ゆっくり 1 目盛りずつなら必ず 1 行、速く回せば何行も
void TimelineView::wheelRows(double delta)
{
    constexpr double kDeltaPerRow = 0.15;
    const auto now  = juce::Time::getMillisecondCounter();
    const bool slow = now - lastWheelMs > 150;
    lastWheelMs = now;
    if (slow)
    {
        wheelAccumY = 0.0;
        scrollByTracks(delta > 0.0 ? -1 : 1);
        return;
    }
    if ((delta > 0.0) != (wheelAccumY > 0.0)) wheelAccumY = 0.0;   // 向きを変えたら数え直す
    wheelAccumY += delta;
    const int rows = (int) (wheelAccumY / kDeltaPerRow);
    wheelAccumY -= rows * kDeltaPerRow;
    scrollByTracks(-juce::jlimit(-16, 16, rows));
}
