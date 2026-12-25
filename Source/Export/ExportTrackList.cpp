// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "ExportTrackList.h"
#include "../UI/SegmentButtons.h"
#include "../Localisation.h"

namespace { constexpr float kCorner = 6.0f; }

ExportTrackList::Row::Row(const TrackInfo& info)
    : index(info.index), tick(info.name), pre("Pre"), post("Post"), mono(tr(u8"モノ")), stereo(tr(u8"ステレオ"))
{
    tick.setToggleState(true, juce::dontSendNotification);
    tick.setColour(juce::ToggleButton::textColourId, info.colour.brighter(0.4f));
    tick.setTooltip(info.name);
    tick.setClickingTogglesState(false);   // 一覧の mouseDown / mouseDrag が切り替える
    SegmentButtons::setUp({ &pre, &post }, 1);
    SegmentButtons::setUp({ &mono, &stereo }, 2);
    pre .setTooltip(tr(u8"クリップゲインのみ反映"));
    post.setTooltip(tr(u8"トラックVol/Pan/マスターまで反映"));
    pre.setToggleState(true, juce::dontSendNotification);
    (info.isStereoByDefault ? stereo : mono).setToggleState(true, juce::dontSendNotification);
    for (auto* c : std::initializer_list<juce::Component*> { &tick, &pre, &post, &mono, &stereo }) addAndMakeVisible(c);
}

void ExportTrackList::Row::resized()
{
    auto r = getLocalBounds().withTrimmedLeft(6).withTrimmedRight(5).reduced(0, 4);
    SegmentButtons::layOut({ &mono, &stereo }, r.removeFromRight(110));
    r.removeFromRight(5);
    SegmentButtons::layOut({ &pre, &post }, r.removeFromRight(78));
    r.removeFromRight(5);
    tick.setBounds(r);
}

ExportTrackList::ExportTrackList(const std::vector<TrackInfo>& tracks)
{
    for (auto& t : tracks)
    {
        auto* row = rows.add(new Row(t));
        row->tick.addMouseListener(this, false);
        content.addAndMakeVisible(row);
    }
    viewport.setViewedComponent(&content, false);
    viewport.setScrollBarsShown(true, false);
    viewport.setColour(juce::ScrollBar::backgroundColourId, juce::Colours::transparentBlack);   // 枠と一体に見せる
    viewport.getVerticalScrollBar().setSingleStepSize(rowHeight);
    addAndMakeVisible(viewport);
}

bool ExportTrackList::isAllTicked() const
{
    return ! rows.isEmpty() && std::all_of(rows.begin(), rows.end(), [](const Row* r) { return r->tick.getToggleState(); });
}

void ExportTrackList::tickAll(bool on) { tickRows(0, rows.size() - 1, on); }

void ExportTrackList::tickRows(int from, int to, bool on)
{
    for (int i = juce::jmin(from, to); i <= juce::jmax(from, to); ++i)
        if (auto* row = rows[i]) row->tick.setToggleState(on, juce::dontSendNotification);
    if (onTicksChanged) onTicksChanged();
}

void ExportTrackList::writeTo(ExportEngine::Options& o) const
{
    for (auto* row : rows)
        if (row->tick.getToggleState())
        {
            o.selectedTrackIndices.push_back(row->index);
            o.trackChannelsMap[row->index] = row->stereo.getToggleState() ? 2 : 1;
            o.trackPreFaderMap[row->index] = row->pre.getToggleState();
        }
}

void ExportTrackList::mouseDown(const juce::MouseEvent& e)
{
    for (int i = 0; i < rows.size(); ++i)
        if (&rows[i]->tick == e.eventComponent)
        {
            lastRow   = i;
            dragTicks = ! rows[i]->tick.getToggleState();
            tickRows(i, i, dragTicks);
        }
}

void ExportTrackList::mouseDrag(const juce::MouseEvent& e)
{
    if (lastRow < 0) return;
    // 速くなぞると間の行を飛ばして届くので、前に通った行からまとめて変える
    const int row = juce::jlimit(0, rows.size() - 1, e.getEventRelativeTo(&content).getPosition().getY() / rowHeight);
    tickRows(std::exchange(lastRow, row), row, dragTicks);
}

void ExportTrackList::resized()
{
    // 行の途中で切れないように、一覧の高さは行の高さの倍数にする (余りは下の余白)。上下の余白は角の丸みより広く取る
    auto area = frame().reduced(4, 8);
    area.removeFromBottom(area.getHeight() % rowHeight);
    viewport.setBounds(area);

    const int height = juce::jmax(1, rows.size()) * rowHeight;
    const int bar    = height > area.getHeight() ? viewport.getScrollBarThickness() : 0;   // 右端のボタンを隠さない
    content.setSize(juce::jmax(200, area.getWidth() - bar), height);
    for (int i = 0; i < rows.size(); ++i) rows[i]->setBounds(0, i * rowHeight, content.getWidth(), rowHeight);
}

void ExportTrackList::paint(juce::Graphics& g)
{
    g.setColour(juce::Colour(0xff181a1f));
    g.fillRoundedRectangle(frame().toFloat(), kCorner);
}

void ExportTrackList::paintOverChildren(juce::Graphics& g)
{
    // 中身の四隅が枠の丸みからはみ出さないように、角の外側を背景の色で塗ってから枠線を引く
    const auto f = frame().toFloat();
    juce::Path corners;
    corners.setUsingNonZeroWinding(false);
    corners.addRectangle(f.expanded(1.0f));
    corners.addRoundedRectangle(f, kCorner);
    g.setColour(juce::Colour(0xff26282e));
    g.fillPath(corners);
    g.setColour(juce::Colour(0xff3a3d42));
    g.drawRoundedRectangle(f, kCorner, 1.0f);
}

void ExportTrackList::RowViewport::visibleAreaChanged(const juce::Rectangle<int>& area)
{
    const int y = (area.getY() + rowHeight / 2) / rowHeight * rowHeight;
    if (y != area.getY()) setViewPosition(area.getX(), y);   // もう 1 度ここへ来て落ち着く
}

void ExportTrackList::Content::paint(juce::Graphics& g)
{
    g.setColour(juce::Colour(0xff2c2f34));
    for (int y = rowHeight; y < getHeight(); y += rowHeight) g.fillRect(8, y - 1, getWidth() - 16, 1);
}
