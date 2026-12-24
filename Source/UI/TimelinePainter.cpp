// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "TimelinePainter.h"
#include "../AppColours.h"
#include "../Localisation.h"
#include "../Tracks/MidiClip.h"
#include "LanePainter.h"

void TimelinePainter::paint(juce::Graphics& g, juce::Rectangle<int> screen, const TimelineGesture* gesture)
{
    const auto area = scene.layout.area();
    waves.screen = screen;
    {
        juce::Graphics::ScopedSaveState saved(g);
        g.reduceClipRegion(area);   // ルーラーにはみ出させない
        if (scene.tracks.getTrackCount() == 0)
        {
            g.setColour(AppColours::textDim);
            g.setFont(juce::FontOptions(13.0f));
            g.drawText(tr(u8"トラックを追加して始めましょう"), area, juce::Justification::centred);
            return;
        }

        grid(g, area);
        const auto visible = g.getClipBounds();
        for (int i = 0; i < scene.tracks.getTrackCount(); ++i)
        {
            const auto row = scene.layout.trackSpan(i);
            if (row.height <= 0 || row.bottom() < visible.getY() || row.top > visible.getBottom()) continue;   // 高さ 0 = 閉じたフォルダの中
            auto& t = *scene.tracks.getTrack(i);
            const juce::Rectangle<int> bounds { area.getX(), row.top, area.getWidth(), row.height };
            if (t.isFolderTrack()) folder(g, t, bounds);
            else                   track(g, t, bounds);
        }
        selectedRange(g, area);
        if (gesture != nullptr) gesture->paintUnderPlayhead(g);

        if (const float x = (float) scene.layout.xOf(scene.playheadSecs); x >= 0 && x <= area.getRight())
        {
            g.setColour(AppColours::playhead);
            g.drawLine(x, (float) area.getY(), x, (float) area.getBottom(), 2.0f);
        }
    }
    waves.trimIfGrown();
}

//==============================================================================
// 小節線 (明るめ) と、グリッドの間隔の細い線 (暗め)。グリッドが Off なら描かない。クリップの下に、全トラック共通で
// 1 回だけ描く (トラックごとに描くと、速くスクロールした時にカクつく)
void TimelinePainter::grid(juce::Graphics& g, juce::Rectangle<int> area)
{
    if (scene.layout.pixelsPerBeat <= 0.5 || scene.settings.snapMode == SnapMode::Off) return;
    collectGridLines(area, g.getClipBounds().getX(), g.getClipBounds().getRight());

    // トラックの無い余白には引かない
    const float top    = (float) area.getY();
    const float bottom = (float) juce::jmin(area.getBottom(), area.getY() + scene.tracks.getTotalHeight() - scene.layout.scrollY);
    if (bottom <= top) return;
    g.setColour(AppColours::rulerLine.withAlpha(0.08f));
    for (const float x : gridLines) g.drawLine(x, top, x, bottom, 1.0f);
    g.setColour(AppColours::rulerLineBright.withAlpha(0.15f));
    for (const float x : barLines)  g.drawLine(x, top, x, bottom, 1.0f);
}

// [from, to] に入る線を集める。途中の拍子 / テンポの変更に合わせ、小節を頭から順にたどる
void TimelinePainter::collectGridLines(juce::Rectangle<int> area, int from, int to)
{
    barLines.clear();
    gridLines.clear();
    const auto&  layout   = scene.layout;
    const auto&  changes  = scene.settings.bpmChanges;
    const double pxPerSec = layout.pixelsPerBeat * (layout.bpm / 60.0);
    const auto   toX      = [&](double secs) { return area.getX() + secs * pxPerSec - layout.scrollX; };
    // 間隔を拍の数で表す (音の長さなので、テンポに依らない)。「小節」は小節線そのものがグリッドなので、細い線は出さない
    // (4 拍固定で、6/4 などでは小節の途中に意味の無い線が出る)。間隔が狭すぎて塗りに見える時も同じ
    const double unit = snapModeUnitSecs(scene.settings.snapMode, layout.bpm) / juce::jmax(1e-9, 60.0 / juce::jmax(1.0, layout.bpm));
    const bool   fine = unit > 1e-6 && scene.settings.snapMode != SnapMode::Bar && unit * layout.pixelsPerBeat >= 6.0;

    double t = 0.0;
    std::vector<double> beats;   // 小節の中の拍の時刻 (最後は次の小節の頭)
    for (int bar = 1; bar <= 100000; ++bar)
    {
        const int count = juce::jmax(1, scene.beatsInBar(bar));
        beats.assign(1, t);
        for (int beat = 0; beat < count; ++beat) beats.push_back(t = TempoMap::advance(t, 1.0, layout.bpm, changes));

        const double left = toX(beats.front()), right = toX(t);
        if (right < area.getX()) continue;
        if (left > area.getRight()) break;
        if (right < from || left > to) continue;
        barLines.push_back((float) left);
        if (! fine) continue;
        for (double at = unit; at < (double) count - 1e-6; at += unit)   // 小節の頭は小節線が受け持つ
        {
            const int beat = (int) at;
            const float x = (float) toX(TempoMap::advance(beats[(size_t) beat], at - (double) beat, layout.bpm, changes));
            if (x >= from && x <= to) gridLines.push_back(x);
        }
    }
}

//==============================================================================
// フォルダの行: 中のクリップの範囲を帯で描く (閉じていても中身の分量が分かる)
void TimelinePainter::folder(juce::Graphics& g, const Track& parent, juce::Rectangle<int> row) const
{
    g.setColour(parent.getColour().withAlpha(0.06f));
    g.fillRect(row);
    {
        juce::Graphics::ScopedSaveState saved(g);
        g.reduceClipRegion(row);
        for (int i = 0; i < scene.tracks.getTrackCount(); ++i)
        {
            const auto* child = scene.tracks.getTrack(i);
            if (child->getFolderParent() != &parent) continue;
            const auto bar = [&](const auto& clip)
            {
                const int x = scene.layout.left(clip), w = juce::jmax(2, (int) scene.layout.widthOf(clip.getDuration()));
                if (x + w < row.getX() || x > row.getRight()) return;
                g.setColour(child->getColour().withAlpha(0.45f));
                g.fillRoundedRectangle((float) x, (float) (row.getY() + 6), (float) w, (float) juce::jmax(6, row.getHeight() - 12), 2.0f);
            };
            if (const auto* top = child->getLane(0)) for (const auto& c : top->clips) bar(*c);
            for (int n = 0; n < child->getMidiClipCount(); ++n) bar(*child->getMidiClip(n));
        }
    }
    g.setColour(AppColours::separator);
    g.drawLine((float) row.getX(), (float) row.getBottom(), (float) row.getRight(), (float) row.getBottom(), 1.0f);
}

void TimelinePainter::track(juce::Graphics& g, Track& t, juce::Rectangle<int> rows)
{
    if (t.isRecArmed())
    {
        g.setColour(AppColours::recRed.withAlpha(0.06f));
        g.fillRect(rows);
    }
    for (int i = 0; i < t.getVisibleLaneCount(); ++i)
        lane(g, t, i, rows.withY(rows.getY() + t.getLaneTop(i)).withHeight(t.getLaneRowHeight(i)));
    if (const auto* top = t.getLane(0))
        LanePainter::drawCrossfadeGrips(g, scene, *top, rows.withHeight(t.getLaneRowHeight(0)));

    g.setColour(AppColours::separator);
    g.drawLine((float) rows.getX(), (float) rows.getBottom() - 1.0f, (float) rows.getRight(), (float) rows.getBottom() - 1.0f, 1.0f);
}

void TimelinePainter::lane(juce::Graphics& g, Track& t, int laneIdx, juce::Rectangle<int> row)
{
    if (laneIdx % 2 == 1)   // 1 行おきに少し明るく
    {
        g.setColour(juce::Colours::white.withAlpha(0.025f));
        g.fillRect(row);
    }
    {
        juce::Graphics::ScopedSaveState saved(g);
        g.reduceClipRegion(row);
        LanePainter::drawClips(g, scene, waves, t, laneIdx, row);
        if (laneIdx == 0 && t.isMidiTrack())
        {
            LanePainter::drawMidiClips(g, scene, t, row);
            recordingMidi(g, t, row);
        }
        if (t.hasLiveRecording() && laneIdx == t.getLiveRecordingLaneIndex()) recordingAudio(g, t, row);
    }
    // テイクの行の区切り線 (クリップの上に描く) と、左端の印 (左のトラック欄の字下げに対応する)
    if (laneIdx == 0) return;
    const float y = (float) row.getY(), left = (float) row.getX(), right = (float) row.getRight();
    g.setColour(AppColours::background);
    g.drawLine(left, y, right, y, 2.0f);
    g.setColour(AppColours::separatorLight.withAlpha(0.6f));
    g.drawLine(left, y, right, y, 1.0f);
    g.setColour(t.getColour().withAlpha(0.4f));
    g.fillRect(row.getX(), row.getY() + 1, 4, row.getHeight() - 2);
}

//==============================================================================
// 録音中の印。MIDI は範囲だけを示し、ノートは止めた時にクリップとして置く
void TimelinePainter::recordingMidi(juce::Graphics& g, const Track& t, juce::Rectangle<int> row) const
{
    if (! scene.midiRecordingFrom || ! t.isRecArmed()) return;
    const int left = (int) scene.layout.xOf(*scene.midiRecordingFrom), right = (int) scene.layout.xOf(scene.playheadSecs);
    if (right <= left) return;
    const auto box = row.withLeft(left).withRight(right).reduced(0, 1).toFloat();
    g.setColour(t.getColour().withAlpha(0.20f));
    g.fillRoundedRectangle(box, 2.0f);
    g.setColour(AppColours::recRed.withAlpha(0.9f));
    g.drawRoundedRectangle(box, 2.0f, 1.5f);
}

// 録音ボタンを押した位置から後だけを見せる (その前のカウントインと、遅れの補正の分は隠す)。
// 右端は、溜まった量ではなく再生バーに合わせる: 補正の分だけ中身は遅れて届くので、溜まった量で描くと
// 再生バーから離れて見える。まだ届いていない所は枠だけになる
void TimelinePainter::recordingAudio(juce::Graphics& g, Track& t, juce::Rectangle<int> row) const
{
    const double start = t.getRecordingStartPos(), length = juce::jmax(0.0, scene.playheadSecs - start);
    const juce::Rectangle<int> box { (int) scene.layout.xOf(start), row.getY() + 1,
                                     juce::jmax(2, (int) scene.layout.widthOf(length)), row.getHeight() - 2 };
    g.setColour(t.getColour().withAlpha(0.25f));
    g.fillRoundedRectangle(box.toFloat(), 2.0f);
    if (t.getLiveBuffer().getPeakCount() > 0 && length > 0.0)
        t.getLiveBuffer().draw(g, box.reduced(2, 4), t.getColour().brighter(0.9f), t.getLiveBufferLeadSecs(), length,
                               scene.sampleRate, juce::jlimit(0.05f, 4.0f, (float) scene.waveformZoom));
    g.setColour(AppColours::recRed.withAlpha(0.9f));
    g.drawRoundedRectangle(box.toFloat(), 2.0f, 1.5f);
}

//==============================================================================
// 選択範囲。行を選んでいればその行だけ、選んでいなければ縦の全部
void TimelinePainter::selectedRange(juce::Graphics& g, juce::Rectangle<int> area) const
{
    const auto& range = scene.session.range;
    if (! range.exists()) return;
    int left = (int) scene.layout.xOf(range.start), right = (int) scene.layout.xOf(range.end);
    if (right <= area.getX() || left >= area.getRight()) return;
    left  = juce::jmax(left, area.getX());
    right = juce::jmin(right, area.getRight());

    int   top = area.getY(), bottom = area.getBottom();
    float alpha = range.active ? 0.20f : 0.13f;
    const auto cover = [&](const RangeSelection::Row& first, const RangeSelection::Row& last)
    {
        top    = scene.layout.laneSpan(first.track, first.lane).top;
        bottom = scene.layout.laneSpan(last.track, last.lane).bottom();
        alpha *= 1.4f;
    };
    const auto& one = range.row();
    if (const auto rows = range.rows(); rows.size() > 1) cover(rows.front(), rows.back());   // 行は続いているので 1 つの四角で塗れる
    else if (one.track >= 0 && one.lane >= 0 && one.track < scene.tracks.getTrackCount()) cover(one, one);

    const juce::Colour blue { 0xff5a8aaa };
    g.setColour(blue.withAlpha(alpha));
    g.fillRect(left, top, right - left, bottom - top);
    g.setColour(blue.withAlpha(0.7f));
    for (const int x : { left, right }) g.drawLine((float) x, (float) top, (float) x, (float) bottom, 1.0f);
}
