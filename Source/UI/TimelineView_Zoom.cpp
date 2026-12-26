// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 表示の拡大・縮小とスクロール (ホイール / ボタン / ルーラーの縦ドラッグ)

#include "TimelineView.h"
#include "../AppColours.h"

void TimelineView::ZoomButton::paintButton(juce::Graphics& g, bool over, bool down)
{
    // 横は −/＋/全体表示、縦は ＋/−/等倍。各グループの外側だけを丸める。
    const bool vertical = axis == ZoomAxis::amplitude;
    const bool first = action == (vertical ? ZoomAction::in : ZoomAction::out);
    const bool last = action == ZoomAction::reset;
    juce::Path background;
    background.addRoundedRectangle(0, 0, (float) getWidth(), (float) getHeight(), 3, 3,
                                   first, vertical ? first : last, vertical ? last : first, last);
    g.setColour(juce::Colour(down ? 0xffff9c56 : over ? 0xff4a4e54 : 0xff303236));
    g.fillPath(background);
    if (! first)
    {
        g.setColour(juce::Colour(0xff202124));
        g.fillRect(0, 0, vertical ? getWidth() : 1, vertical ? 1 : getHeight());
    }

    juce::Path icon;
    if (last)
    {
        for (float side : { -1.0f, 1.0f })
        {
            icon.startNewSubPath(7 * side, -5.5f);
            icon.lineTo(7 * side, 5.5f);
            icon.startNewSubPath(2 * side, -2.5f);
            icon.lineTo(4.5f * side, 0);
            icon.lineTo(2 * side, 2.5f);
        }
        icon.startNewSubPath(-4.5f, 0);
        icon.lineTo(4.5f, 0);
        if (vertical) icon.applyTransform(juce::AffineTransform::rotation(juce::MathConstants<float>::halfPi));
    }
    else
    {
        icon.startNewSubPath(-5, 0);
        icon.lineTo(5, 0);
        if (action == ZoomAction::in)
        {
            icon.startNewSubPath(0, -5);
            icon.lineTo(0, 5);
        }
    }
    // 普段は、すぐ下の帯の文字 (歌詞パッドなど) と同じ控えめな色
    g.setColour(down ? juce::Colour(0xff1b1b1b) : over ? juce::Colour(0xffffaf73) : AppColours::textDim);
    const auto centre = getLocalBounds().toFloat().getCentre();
    g.strokePath(icon, juce::PathStrokeType(1.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded),
                 juce::AffineTransform::scale(16.0f / 18.0f).translated(centre.x, centre.y));
}

// 横の拡大率と位置を変える。ルーラーとスクロールバーも同じ値にそろえる
void TimelineView::showAt(double newPixelsPerBeat, double newScrollX)
{
    layout.pixelsPerBeat = newPixelsPerBeat;
    layout.scrollX       = juce::jmax(0.0, newScrollX);
    ruler.setPlayheadX(layout.widthOf(scene.playheadSecs));
    ruler.setPixelsPerBeat(layout.pixelsPerBeat);
    ruler.setScrollX(layout.scrollX);
    hScrollBar.setCurrentRange(layout.scrollX, hScrollBar.getCurrentRangeSize(), juce::dontSendNotification);   // 知らせると描き直しが 2 回になる
    resized();
    repaint();
}

// secs の時刻が、表示の左から x の所に来るように拡大率を変える
void TimelineView::zoomAround(double newPixelsPerBeat, double secs, double x)
{
    const double ppb = juce::jlimit(1.0, maxPixelsPerBeat(), newPixelsPerBeat);
    showAt(ppb, secs * (layout.bpm / 60.0) * ppb - x);
}

// 続けて拡大している間は波形を作り直さず、前の画像を伸び縮みさせて描く。止まって少ししてからタイマーが描き直す
void TimelineView::deferWavesWhileZooming()
{
    painter.waves.zooming = true;
    startTimer(70);
}

// 横に動かしている間も同じ。止まるまで延ばすので、長いクリップの描き直しで途中が引っかからない
void TimelineView::deferWavesWhileScrolling()
{
    painter.waves.scrolling = true;
    startTimer(80);
}

void TimelineView::timerCallback()
{
    stopTimer();
    if (painter.waves.settle()) repaint();
}

void TimelineView::scrollBarMoved(juce::ScrollBar* bar, double start)
{
    if (bar == &hScrollBar)
    {
        deferWavesWhileScrolling();
        layout.scrollX = start;
        ruler.setScrollX(start);
    }
    else
    {
        layout.scrollY = (int) start;
        if (onVerticalScroll) onVerticalScroll(layout.scrollY);
    }
    repaint();
}

// 最大は 4 拍が画面の幅に収まる所まで (それ以上は、描くのが重いだけで使い道が無い)。まだ大きさの決まって
// いない時は絞らない (曲に保存した拡大率を、開いた時につぶさないため)
double TimelineView::maxPixelsPerBeat() const
{
    const double width = (double) layout.area().getWidth();
    return width < 50.0 ? 200000.0 : juce::jlimit(50.0, 200000.0, width * 0.25);
}

void TimelineView::setHorizontalZoom(double pixelsPerBeat)
{
    layout.pixelsPerBeat = juce::jlimit(1.0, maxPixelsPerBeat(), pixelsPerBeat);
    resized();
    repaint();
}

// ボタン: 再生バーを画面の中央に置いて 2 倍 / 半分
void TimelineView::zoomByButton(double steps)
{
    zoomAround(layout.pixelsPerBeat * std::pow(2.0, steps), scene.playheadSecs, layout.area().getWidth() * 0.5);
}

void TimelineView::zoomToFitAll()
{
    const double width = (double) layout.area().getWidth();
    if (width <= 0.0) return;
    const double margin = 2.0 * juce::jmax(1, scene.settings.meterNumerator);   // 2 小節分
    const double beats  = juce::jmax(8.0, scene.tracks.getContentEndSeconds() * (layout.bpm / 60.0) + margin);
    showAt(juce::jlimit(1.0, 2000.0, width / beats), 0.0);
}

void TimelineView::zoomWaves(double steps)
{
    scene.waveformZoom = juce::jlimit(0.1, 6.0, scene.waveformZoom * std::pow(1.5, steps));
    repaint();
}

void TimelineView::resetWaveZoom()
{
    scene.waveformZoom = 1.0;   // ピーク 0dB がレーンの高さいっぱい
    repaint();
}

// ── 縦のスクロール ──
int TimelineView::scrollableHeight() const { return juce::jmax(400, scene.tracks.getTotalHeight() + 200); }   // 末尾に余白

int TimelineView::maxScrollY() const
{
    return juce::jmax(0, scrollableHeight() - layout.area().getHeight());
}

void TimelineView::scrollVerticallyTo(int y)
{
    y = juce::jlimit(0, maxScrollY(), y);
    if (y == layout.scrollY) return;
    layout.scrollY = y;
    vScrollBar.setCurrentRange(layout.scrollY, vScrollBar.getCurrentRangeSize());
    if (onVerticalScroll) onVerticalScroll(layout.scrollY);
    repaint();
}

// 行の先頭から先頭へ送る (テイクリストを開いていればテイク 1 つずつ)。steps > 0 = 下
void TimelineView::scrollByRows(int steps)
{
    if (scene.tracks.getTrackCount() <= 0 || steps == 0) return;
    const int bottom = maxScrollY();
    std::vector<int> stops;
    for (int i = 0; i < scene.tracks.getTrackCount(); ++i)
        for (int l = 0; l < scene.tracks.getTrack(i)->getVisibleLaneCount(); ++l)
        {
            const int y = scene.tracks.getTrackY(i) + scene.tracks.getTrack(i)->getLaneTop(l);
            if (l == 0 || y <= bottom) stops.push_back(y);
        }
    if (stops.empty() || stops.back() < bottom) stops.push_back(bottom);

    int current = 0;   // 今の位置か、そのすぐ上の行
    while (current + 1 < (int) stops.size() && stops[(size_t) current + 1] <= layout.scrollY) ++current;
    if (steps < 0 && stops[(size_t) current] != layout.scrollY) ++current;   // 行の途中にいる時の「1 つ上」= その行の先頭
    scrollVerticallyTo(stops[(size_t) juce::jlimit(0, (int) stops.size() - 1, current + steps)]);
}

// トラックの上の部分 (テイクを除く) が見えるまで、最小限だけ動かす
void TimelineView::scrollTrackIntoView(int trackIdx)
{
    const auto* track = scene.tracks.getTrack(trackIdx);
    const int viewH = layout.area().getHeight();
    if (track == nullptr || track->getTotalHeight() <= 0 || viewH <= 0) return;   // 閉じたフォルダの中は動かさない
    const int top = scene.tracks.getTrackY(trackIdx);
    const int end = top + juce::jmin(track->getMainHeight(), viewH);
    if (top < layout.scrollY)              scrollVerticallyTo(top);
    else if (end > layout.scrollY + viewH) scrollVerticallyTo(end - viewH);
}

// ── ホイール ──
void TimelineView::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    // Shift を押していると、OS が縦の動きを横として渡すことがある
    const double larger = std::abs(w.deltaY) > std::abs(w.deltaX) ? w.deltaY : w.deltaX;
    if (e.mods.isShiftDown() && e.mods.isAltDown())                                    zoomWaves(larger);
    else if (e.mods.isCommandDown())                                                   wheelZoom(e.x, w.deltaY);
    else if (e.mods.isShiftDown() || std::abs(w.deltaX) > std::abs(w.deltaY))          wheelSideways(std::abs(w.deltaX) > std::abs(w.deltaY) ? w.deltaX : w.deltaY);
    else if (std::abs(w.deltaY) > 1.0e-4)                                              wheelRows(w.deltaY);
    repaint();
}

void TimelineView::wheelZoom(int mouseX, double delta)
{
    // 1 目盛り (macOS では約 0.19) で約 2 倍。拡大の幅が 5 桁あるので、足し算ではなく掛け算で変える
    constexpr double kGain = 5.3;
    const auto   area = layout.area();
    const double ppb  = layout.pixelsPerBeat * std::pow(2.0, delta * kGain);
    if (scene.settings.zoomToMousePosition)
    {
        const int x = juce::jlimit(0, juce::jmax(0, area.getWidth() - 1), mouseX - area.getX());
        zoomAround(ppb, layout.timeAt(x), x);
    }
    else zoomAround(ppb, scene.playheadSecs, area.getWidth() * 0.5);
    deferWavesWhileZooming();
}

void TimelineView::wheelSideways(double delta)
{
    layout.scrollX = juce::jmax(0.0, layout.scrollX - delta * 200.0);
    ruler.setScrollX(layout.scrollX);
    hScrollBar.setCurrentRange(layout.scrollX, hScrollBar.getCurrentRangeSize(), juce::dontSendNotification);
    painter.waves.zooming = false;   // 直前の拡大の「作り直さない」が残っていると、動かした先の端が一瞬空く
    deferWavesWhileScrolling();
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
        wheelLeft = 0.0;
        scrollByRows(delta > 0.0 ? -1 : 1);
        return;
    }
    if ((delta > 0.0) != (wheelLeft > 0.0)) wheelLeft = 0.0;   // 向きを変えたら数え直す
    wheelLeft += delta;
    const int rows = (int) (wheelLeft / kDeltaPerRow);
    wheelLeft -= rows * kDeltaPerRow;
    scrollByRows(-juce::jlimit(-16, 16, rows));
}
